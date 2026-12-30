#!/usr/bin/env lua5.5
-- Informational PTY comparison with Micro, when available on PATH.
local ffi = require('ffi')
ffi.cdef[[
typedef long ssize_t; typedef unsigned long size_t;
struct winsize { unsigned short row, col, xp, yp; };
struct pollfd { int fd; short events, revents; };
struct timespec { long sec, nsec; };
int openpty(int *, int *, char *, void *, struct winsize *);
int fork(void); int dup2(int,int); int close(int); int execvp(const char *, char *const[]);
ssize_t read(int,void *,size_t); ssize_t write(int,const void *,size_t);
int poll(struct pollfd *,unsigned long,int); int clock_gettime(int,struct timespec *);
int usleep(unsigned int); int waitpid(int,int *,int); int kill(int,int);
int setenv(const char *,const char *,int); int access(const char *,int);
int setsid(void); int ioctl(int, unsigned long, ...);
char *mkdtemp(char *); void _exit(int);
]]
local C = ffi.C
local child, master, root
local function now()
    local t = ffi.new('struct timespec[1]'); assert(C.clock_gettime(1,t)==0)
    return tonumber(t[0].sec) + tonumber(t[0].nsec)/1e9
end
local function available(name)
    for dir in ((os.getenv('PATH') or '')..':'):gmatch('(.-):') do
        local d = dir == '' and '.' or dir
        local path = d..'/'..name
        if C.access(path,1)==0 then return path end
    end
end
local function cleanup_child()
    if child then C.kill(child,9); C.waitpid(child,nil,0); child=nil end
    if master then C.close(master); master=nil end
end
local function measure(cmd, path)
    local m,s=ffi.new('int[1]'),ffi.new('int[1]')
    local size=ffi.new('struct winsize',{24,80,0,0})
    assert(C.openpty(m,s,nil,nil,size)==0, 'openpty failed')
    master=m[0]
    local args=ffi.new('char *[3]')
    local a,b=ffi.new('char[?]',#cmd+1,cmd),ffi.new('char[?]',#path+1,path)
    args[0],args[1]=a,b
    local start=now(); child=C.fork()
    if child < 0 then child=nil; C.close(s[0]); error('fork failed') end
    if child == 0 then
        if C.setsid() < 0 or C.ioctl(s[0], 0x540e, ffi.cast('int', 0)) < 0 then C._exit(126) end
        C.dup2(s[0],0); C.dup2(s[0],1); C.dup2(s[0],2)
        C.close(m[0]); C.close(s[0]); C.setenv('TERM','xterm-256color',1)
        C.setenv('TAM_EDIT_CONFIG_HOME',root..'/cfg',1)
        C.execvp(a,args); C._exit(127)
    end
    C.close(s[0])
    local p=ffi.new('struct pollfd[1]'); p[0].fd=master; p[0].events=1
    local buf=ffi.new('char[4096]')
    local function receive(deadline, interval)
        while now()<deadline do
            local timeout=math.max(0, math.min(interval, math.ceil((deadline-now())*1000)))
            local n=C.poll(p,1,timeout)
            if n>0 then
                local count=C.read(master,buf,4096)
                if count>0 then return now() end
                error('PTY read failed or editor exited')
            elseif n<0 and ffi.errno()~=4 then error('PTY poll failed') end
        end
    end
    local first=receive(start+5,200)
    C.usleep(150000)
    local f=io.open('/proc/'..child..'/status','r'); local rss
    if f then for line in f:lines() do local v=line:match('^VmHWM:%s*(%d+)'); if v then rss=tonumber(v); break end end; f:close() end
    local key_start=now(); assert(C.write(master,'x',1)==1,'PTY write failed')
    local key=receive(key_start+1,100)
    assert(C.write(master,'\17\17',2)==2,'PTY quit failed')
    local deadline=now()+2
    while now()<deadline do
        local n=C.waitpid(child,nil,1)
        if n==child then child=nil; break end
        assert(n>=0,'waitpid failed'); C.usleep(10000)
    end
    cleanup_child()
    return first and (first-start)*1000, rss, key and (key-key_start)*1000
end
local function fmt(v, unit) return v and string.format('%.2f %s',v,unit) or 'n/a' end
local function run()
    local bin='build/tam-edit'; local f=io.open(bin,'rb')
    assert(f,'build/tam-edit not found; run make first')
    local size=f:seek('end'); f:close()
    print(string.format('Binary size (unstripped): %.2f MB (target <= 5.00 MB)',size/1048576))
    local template=ffi.new('char[?]',32,'/tmp/tam-edit-bench-XXXXXX')
    assert(C.mkdtemp(template)~=nil,'mkdtemp failed'); root=ffi.string(template)
    local big=root..'/big.c'; f=assert(io.open(big,'w'))
    for i=0,9999 do assert(f:write(string.format('int var_%d = %d; /* comment %d */\n',i,i,i))) end
    assert(f:close()); local empty=root..'/empty.txt'; f=assert(io.open(empty,'w')); assert(f:write('hello\n')); assert(f:close())
    local fp,_,key=measure(bin,empty); local fp10,rss,key10=measure(bin,big)
    assert(fp and key and fp10 and rss and key10,'tam-edit measurement unavailable')
    print(string.format('tam-edit 80x24 startup:      %.2f ms (target <= 25.00 ms)',fp))
    print(string.format('tam-edit 80x24 keystroke:    %.2f ms (target <= 16.00 ms)',key))
    print(string.format('tam-edit 10k-line startup:   %.2f ms',fp10))
    print(string.format('tam-edit 10k-line keystroke: %.2f ms (target <= 50.00 ms)',key10))
    print(string.format('tam-edit 10k-line VmHWM:     %.2f MB (target <= 15.00 MB)',rss/1024))
    local micro=available('micro')
    if micro then
        local mf,_,mk=measure(micro,empty); local _,mr,mk10=measure(micro,big)
        print('micro    80x24 startup:      '..fmt(mf,'ms')..', key='..fmt(mk,'ms'))
        print('micro    10k-line VmHWM:     '..fmt(mr and mr/1024,'MB')..', key='..fmt(mk10,'ms'))
    end
end
local ok,err=xpcall(run,debug.traceback)
cleanup_child()
if root then os.execute("/usr/bin/rm -rf -- '"..root.."'") end
if not ok then io.stderr:write(err,'\n'); os.exit(1) end
