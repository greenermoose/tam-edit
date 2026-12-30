local ffi = require('ffi')
ffi.cdef[[
typedef long ssize_t; typedef unsigned long size_t;
struct pollfd { int fd; short events; short revents; };
struct winsize { unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel; };
struct timespec { long tv_sec, tv_nsec; }; int clock_gettime(int, struct timespec *);
int forkpty(int *, char *, void *, void *); int fork(void);
int execv(const char *, char *const[]); int dup2(int,int); int close(int);
ssize_t read(int, void *, size_t); ssize_t write(int, const void *, size_t);
int poll(struct pollfd *, unsigned long, int);
int ioctl(int, unsigned long, ...);
long syscall(long, ...);
int waitpid(int, int *, int); int kill(int,int); int setenv(const char *,const char *,int);
int unsetenv(const char *); char *mkdtemp(char *); int mkdir(const char *, unsigned int);
void _exit(int);
]]
local C = ffi.C
local rootbuf = ffi.new('char[?]', 32, '/tmp/tam-edit-pty-XXXXXX')
assert(C.mkdtemp(rootbuf) ~= nil, 'mkdtemp failed')
local root = ffi.string(rootbuf)
local child, master
local function file(path, data)
    local f = assert(io.open(path, 'w')); assert(f:write(data)); assert(f:close())
end
local function readfile(path)
    local f = assert(io.open(path, 'r')); local s = f:read('*a'); f:close(); return s
end
local function mkdir(path) assert(C.mkdir(path, 448) == 0, 'mkdir: '..path) end
local function now()
    local clock = ffi.new('struct timespec[1]')
    assert(C.clock_gettime(1, clock) == 0)
    return tonumber(clock[0].tv_sec) + tonumber(clock[0].tv_nsec) / 1e9
end
-- Bytes the editor has read so far, and whether it now waits in poll().
local function bytes_read()
    local f = io.open('/proc/'..child..'/io'); local s = f and f:read('a'); if f then f:close() end
    return tonumber(s and s:match('rchar: (%d+)'))
end
local function waiting()
    local f = io.open('/proc/'..child..'/wchan'); local s = f and f:read('a'); if f then f:close() end
    return s ~= nil and s:find('poll', 1, true) ~= nil
end
local function argv(args)
    local a = ffi.new('char *[?]', #args + 1)
    local keep = {}
    for i, v in ipairs(args) do keep[i] = ffi.new('char[?]', #v+1, v); a[i-1] = keep[i] end
    return a, keep
end
local function env(extra)
    C.setenv('HOME', root, 1); C.setenv('XDG_CONFIG_HOME', root..'/config', 1)
    C.setenv('TAM_EDIT_CONFIG_HOME', root..'/config', 1)
    C.setenv('XDG_RUNTIME_DIR', root..'/runtime', 1); C.unsetenv('TAMLINUX_ACTIONS_FILE')
    C.unsetenv('DISPLAY'); C.unsetenv('WAYLAND_DISPLAY')
    if extra then for k,v in pairs(extra) do if v == false then C.unsetenv(k) else C.setenv(k,v,1) end end end
end
local function spawn(args, extra)
    local fd = ffi.new('int[1]'); local a, keep = argv(args)
    local size = ffi.new('struct winsize', {24, 80, 0, 0})
    local pid = C.forkpty(fd, nil, nil, size); assert(pid >= 0, 'forkpty failed')
    if pid == 0 then env(extra); C.execv(a[0], a); C._exit(127) end
    child, master = pid, fd[0]
end
-- Collect output until the editor has read `target` bytes in all and waits
-- for more input, so the next key meets a finished screen. Without a target,
-- the first output must have appeared. Stops when the editor exits.
local function drain(target)
    local p = ffi.new('struct pollfd[1]'); p[0].fd = master; p[0].events = 1
    local out, buf, total = {}, ffi.new('char[65536]'), 0
    local deadline = now() + 3
    while true do
        local seen = target and (bytes_read() or 0) >= target or not target and total > 0
        local settled = seen and waiting()
        if C.poll(p, 1, settled and 0 or 1) > 0 then
            local n = tonumber(C.read(master, buf, 65536)); if n <= 0 then break end
            total = total + n; assert(total <= 4 * 1024 * 1024, 'PTY output limit exceeded')
            out[#out+1] = ffi.string(buf,n)
        elseif settled then break end
        assert(now() < deadline, 'the editor did not finish its input')
    end
    return table.concat(out)
end
local function send(s)
    local target = assert(bytes_read(), 'the editor is gone') + #s
    assert(C.write(master,s,#s) == #s, 'pty write failed')
    return drain(target)
end
local function wait(ms)
    local status, p = ffi.new('int[1]'), ffi.new('struct pollfd[1]')
    p[0].fd = tonumber(C.syscall(434, ffi.cast('int', child), ffi.cast('int', 0))); p[0].events = 1
    local ended = C.poll(p, 1, ms) > 0
    C.close(p[0].fd)
    assert(ended, 'editor did not exit before timeout')
    assert(C.waitpid(child, status, 0) == child); child = nil
    return tonumber(status[0])
end
local function finish()
    assert(wait(2000) == 0, 'editor exited unsuccessfully')
    C.close(master); master = nil
end
local function cli(args, extra)
    spawn(args, extra); local output = drain(math.huge); local status = wait(2000)
    C.close(master); master = nil; return status, output
end
local function check(s, fragment) assert(s:find(fragment,1,true), 'missing '..fragment..' in '..s) end
local function click(col, row)
    return send(('\27[<0;%d;%dM\27[<0;%d;%dm'):format(col, row, col, row))
end
local function resize(rows, cols)
    local size = ffi.new('struct winsize[1]', {{rows, cols, 0, 0}})
    assert(C.ioctl(master, 0x5414, size) == 0, 'TIOCSWINSZ failed')
    return drain()
end
local function position(s)
    local row, col
    for r,c in s:gmatch('\27%[(%d+);(%d+)H') do row,col=r,c end
    return row,col
end
local function cursor_visible(s)
    local state
    for v in s:gmatch('\27%[%?25([hl])') do state=v end
    return state
end
local function run()
    mkdir(root..'/config')
    mkdir(root..'/runtime')
    local status, out = cli({'./build/tam-edit','--version'})
    assert(status == 0, '--version failed'); check(out, 'tam-edit '..readfile('VERSION'):match('^%s*(.-)%s*$'))
    print('[PASS] CLI --version output verified')
    local ini = root..'/check.ini'
    file(ini, '[settings]\nsoftwrap = true\nwordwrap = true\ntabsize = 4\ncolorscheme = default\n\n[bindings]\nAlt-w = togglelocal softwrap\nCtrl-t = AddTab\n')
    status,out = cli({'./build/tam-edit','--check-config',ini}); assert(status == 0, out); check(out,'Configuration check passed successfully')
    print('[PASS] CLI --check-config validation verified')
    mkdir(root..'/micro'); file(root..'/micro/settings.json','{\n // comment\n "softwrap": true,\n "tabsize": 2,\n}\n')
    file(root..'/micro/bindings.json','{\n "Alt-w": "togglelocal softwrap",\n "Ctrl-t": "AddTab",\n}\n')
    -- Without a desktop, --gui says so and edits here. -- ends the options.
    file(root..'/-x', 'dash\n')
    spawn({'./build/tam-edit','--gui','--',root..'/-x'}, {TAM_UI=false})
    out = drain(); check(out, 'dash'); check(out, 'No window')
    send('\17'); finish()
    status,out = cli({'./build/tam-edit','-x'})
    assert(status ~= 0 and out:find('unknown option', 1, true), out)
    status,out = cli({'./build/tam-edit','--import-micro-config',root..'/micro'}, {TAM_EDIT_CONFIG_HOME=false})
    assert(status == 0,out); local imported=root..'/config/tam-edit/settings.ini'; readfile(imported)
    status,out=cli({'./build/tam-edit','--check-config',imported}, {TAM_EDIT_CONFIG_HOME=false}); assert(status == 0,out)
    print('[PASS] CLI --import-micro-config JSON5 migration verified')
    local p=root..'/smoke'; spawn({'./build/tam-edit',p}); drain(); send('Hello Milestone 1'); send('\19')
    check(readfile(p),'Hello Milestone 1'); print('[PASS] PTY insert and Ctrl-S save verified')
    send('\26'); send('\19'); out=readfile(p); assert(out == '' or out == '\n',out); print('[PASS] PTY Ctrl-Z undo verified')
    send('Done'); send('\17'); send('\r')
    check(send('\17'), 'Discard')
    send('y'); finish(); print('[PASS] PTY dirty-quit confirmation and clean exit verified')
    local p1,p2=root..'/tab1',root..'/tab2'; spawn({'./build/tam-edit',p1,p2}); drain()
    send('AlphaTab'); send('\19'); send('\5'); send('tabnext\r'); send('BetaTab'); send('\19')
    send('\5'); send('vsplit\r'); send('-SplitText'); send('\19'); send('\5'); send('unsplit\r'); send('\17'); finish()
    check(readfile(p1),'AlphaTab'); out=readfile(p2); check(out,'BetaTab'); check(out,'-SplitText')
    print('[PASS] PTY multi-tab file loading, split tree, and shared editing verified')
    p=root..'/replace'; file(p,'a=1 b=2\n'); spawn({'./build/tam-edit',p}); drain(); send('\5'); send('replaceall ([a-z]+)=([0-9]+) $1:$2\r'); send('\19'); send('\5'); send('help commands\r'); send('\17'); finish()
    assert(readfile(p):match('^%s*(.-)%s*$') == 'a:1 b:2'); print('[PASS] PTY Milestone 4 replaceall, help, save, and clean quit verified')
    p=root..'/plus'; file(p,'line1\nline2\nhello_world\n'); spawn({'./build/tam-edit','+3:6',p}); drain(); send('!'); send('\19'); send('\17'); finish(); check(readfile(p),'hello!_world')
    print('[PASS] PTY +LINE:COL startup jump verified')
    for _,soft in ipairs({false,true}) do
        local cfg=root..(soft and '/soft' or '/hard'); mkdir(cfg); file(cfg..'/settings.ini','[settings]\nsoftwrap = '..tostring(soft)..'\n')
        p=cfg..'/arrow'; file(p,'first\n'..string.rep('A',90)..'\nthird\n'); spawn({'./build/tam-edit',p},{TAM_EDIT_CONFIG_HOME=cfg, HOME=cfg}); drain()
        local r,c=position(send('\27[B')); assert(r=='3' and c=='5', 'Down1 '..tostring(r)..','..tostring(c))
        r,c=position(send('\27[C\27[C')); assert(r=='3' and c=='7','Right2 '..tostring(r)..','..tostring(c))
        r=position(send('\27[B')); assert(r=='4','Down2 '..tostring(r))
        if soft then r=position(send('\27[B')); assert(r=='5','Down3 '..tostring(r)) end
        r=position(send('\27[A\27[D')); assert(r==(soft and '4' or '3'),'Up+Left '..tostring(r))
        send('\17'); finish()
    end
    print('[PASS] PTY arrow keys (softwrap=false and softwrap=true) verified')
    p=root..'/word'; file(p,'hello world\n'); spawn({'./build/tam-edit','+1:12',p}); drain(); send('\27\127'); send('\19'); send('\17'); finish(); assert(readfile(p)=='hello \n')
    print('[PASS] PTY DeleteWordLeft (Alt-Backspace) verified')
    for _,term in ipairs({'linux','xterm-256color'}) do
        p=root..'/keys-'..term; file(p,'alpha beta\nkeep\n'); spawn({'./build/tam-edit',p},{TERM=term}); drain()
        if term=='linux' then send('\27.\27m\27.') else send('\27[1;5C\27[1;6C') end
        out=send('\3'); assert((out:find('\27]52;c;YmV0YQ==\7',1,true) ~= nil)==(term~='linux'),out)
        send('\11\22\19'); assert(readfile(p)=='betakeep\n',term..': '..readfile(p))
        if term=='linux' then send('\27<\27d') else send('\27[1;5H\27[3;5~') end
        send('\27[20'); send('0~new\nline\27[2'); send('01~\19'); assert(readfile(p)=='new\nline\n',term..': '..readfile(p))
        send('\17'); assert(wait(2000)==0); C.close(master); master=nil
    end
    print('[PASS] Standard shortcuts, OSC 52, console clipboard and split paste framing')
    p=root..'/drag'; file(p,'alpha beta\ngamma\n'); spawn({'./build/tam-edit',p}); out=drain()
    check(out,'\27[?1002h'); check(out,'\27[?1006h')
    -- The ruler takes four columns: 'beta' starts at column 11.
    send('\27[<0;11;2M'); send('\27[<32;13;2M'); send('\27[<32;15;2M'); send('\27[<0;15;2m')
    check(send('\3'),'\27]52;c;YmV0YQ==\7')
    send('\24'); send('\27[<0;10;3M\27[<0;10;3m'); send('\22'); send('\19')
    assert(readfile(p)=='alpha \ngammabeta\n','drag: '..readfile(p))
    out=send('\17'); finish(); check(out,'\27[?1002l')
    print('[PASS] PTY mouse drag, copy, cut, paste and save verified')
    p=root..'/right'; file(p,'alpha beta\ngamma\n'); spawn({'./build/tam-edit',p}); drain()
    send('\27[<0;11;2M'); send('\27[<32;15;2M'); send('\27[<0;15;2m'); send('\3')
    -- Click after 'gamma', then right click far from there.
    send('\27[<0;10;3M\27[<0;10;3m'); send('\27[<2;5;2M\27[<2;5;2m'); send('\19')
    assert(readfile(p)=='alpha beta\ngammabeta\n','right click: '..readfile(p))
    send('\17'); finish()
    print('[PASS] PTY right click paste verified')

    p1,p2=root..'/tab-one',root..'/tab-two'
    file(p1,'alpha alpha\n'); file(p2,'second\n')
    spawn({'./build/tam-edit',p1,p2}); out=drain()
    assert(cursor_visible(out)=='h', 'cursor not shown on startup')
    check(out,'v'..readfile('VERSION'):match('^%s*(.-)%s*$'))
    check(click(2,24),'Guide'); send('\7')
    send('\27n'); send('gq'); send('\19')
    assert(readfile(p2)=='gqsecond\n')
    send('\27p'); send('\27N'); send('\27N'); send('x'); send('\19')
    assert(readfile(p1)=='x x\n')
    send('\26'); send('\27[H'); send('\27N'); send('\27N')
    send('\27P'); send('z'); send('\19')
    assert(readfile(p1)=='z alpha\n', readfile(p1))
    send('\x1b2'); send('!'); send('\19')
    assert(readfile(p2)=='gq!second\n')
    click(15,1); send('\27[A'); send('\27[H'); send('?'); send('\19')
    assert(readfile(p1)=='?z alpha\n')
    local small = resize(4,18)
    assert(cursor_visible(small)=='l', 'cursor not hidden when too small')
    check((small:gsub('\27%[[0-9;?]*[A-Za-z]', '')), 'Window too small')
    local restored = resize(24,80)
    assert(cursor_visible(restored)=='h', 'cursor not restored after resize')
    send('\17'); finish()
    print('[PASS] Shared Guide, tab controls, cursor bindings, and resize')

    p=root..'/prompt'; file(p,'one\ntwo two\n'); spawn({'./build/tam-edit',p}); drain()
    send('\27e'); send('goto 2\r')
    send('\27e'); send('\27[A'); send('\r')
    send('\27e'); send('show tabsiz'); send('\27[Z'); check(send('\r'),'tabsize')
    send('\6'); send('two'); check(send('\7'),'Guide'); send('\7')
    if send('\27') == '' then drain() end
    send('\27e'); send('replace two three\r')
    send('\27[200~a\27[201~')
    local answer = send('a'); check(answer,'Replaced')
    send('\19'); assert(readfile(p)=='one\nthree three\n')
    send('\27[200~first\nsecond\27[201~'); send('\26'); send('\19')
    assert(readfile(p)=='one\nthree three\n')
    send('\17'); finish()
    print('[PASS] Prompt history, completion, help, confirmation and grouped paste')

    mkdir(root..'/config/tamlinux'); mkdir(root..'/config/tamlinux/keys')
    local keyfile=root..'/config/tamlinux/keys/tam-edit.keys'
    local legacy=root..'/config/settings.ini'
    file(legacy,'[bindings]\nF6 = EndOfLine\nF8 = command:goto 2\n')
    status,out=cli({'./build/tam-edit','--binds'})
    assert(status==0); check(out,'F6\tline-end'); check(out,'F8\tlegacy-')
    file(keyfile,'version 1\ninclude standard\nbind tam-edit F6 line-end\nbind tam-edit F6 line-start\n')
    status,out=cli({'./build/tam-edit','--binds'})
    assert(status==0); check(out,'F6\tline-start')
    p=root..'/reload'; file(p,'alpha\nbeta\n'); spawn({'./build/tam-edit',p}); drain()
    send('\27[19~'); send('\27[17~'); send('!'); send('\19')
    assert(readfile(p)=='alpha\n!beta\n')
    file(keyfile,'version 1\ninclude standard\nbind tam-edit F6 line-end\n')
    local signal=root..'/runtime/tamlinux/keys-reload/tam-edit'
    if os.execute('command -v tam-keys >/dev/null 2>&1') then
        assert(os.execute("XDG_RUNTIME_DIR='"..root.."/runtime' tam-keys reload tam-edit"))
    else
        file(signal,'')
    end
    check(drain(),'Reloaded keys')
    send('\27[17~'); send('?'); send('\19')
    assert(readfile(p)=='alpha\n!beta?\n')
    file(keyfile,'version 1\ninclude standard\nmalformed\n')
    file(signal,'')
    check(drain(),'tam-edit.keys:3')
    send('\27[H\27[17~'); send('.'); send('\19')
    assert(readfile(p)=='alpha\n!beta?.\n')
    file(keyfile,'version 1\ninclude standard\nunbind tam-edit F6\n')
    send('\5'); check(send('reload keys\r'),'Reloaded keys')
    send('\27[H\27[17~'); send('+'); send('\19')
    assert(readfile(p)=='alpha\n+!beta?.\n')
    send('\17'); finish()
    assert(os.remove(keyfile)); assert(os.remove(legacy))
    print('[PASS] Legacy keys, shared overrides, and both reload routes')

    spawn({'./build/tam-edit'}); drain(); C.close(master); master=nil; wait(3000)
    print('[PASS] PTY hang-up ends tam-edit')
end
local ok, err = xpcall(run, debug.traceback)
if child then C.kill(child,9); C.waitpid(child,nil,0) end
if master then C.close(master) end
os.execute("rm -rf -- '"..root.."'")
if not ok then io.stderr:write(err,'\n'); os.exit(1) end
