# tam-edit keybindings

The editor follows the [Tamlinux keybinding standard](https://github.com/greenermoose/tam-idol/blob/dev/keys/keybindings.md).

- Ctrl+N creates an untitled tab. Ctrl+D closes the active split or tab
  and leaves an untitled buffer when closing the last document.
- Ctrl+R starts the replace command. Ctrl+U reloads the active file.
  Closing its last view or reloading asks before discarding unsaved edits.
  Ctrl+Q checks all tabs before quitting.
- Ctrl+E opens Commands, which also accepts editor commands with arguments.
  Alt+E opens the command prompt. Ctrl+G toggles the Guide for the current
  view or prompt. A dirty quit asks before discarding edits, with No selected.
- Alt+N and Alt+P switch tabs. Alt+T, Alt+Shift+T and Ctrl+PageDown,
  Ctrl+PageUp remain aliases. Alt+1 through Alt+9 choose tabs one through
  nine, and Alt+0 chooses tab ten. Alt+I and Alt+Shift+I switch splits.
- Alt+Shift+N adds a cursor at the next match and Alt+Shift+P removes the
  last added cursor. These actions used Alt+N and Alt+P before 1.6.0.
  Alt+Shift+M adds cursors to the selected lines.
- Alt+J and Alt+Shift+J step through search matches. Alt+F starts literal
  search. Alt+W toggles soft wrap.
- Home goes to column one. The smart-home action toggles between
  indentation and column one. Ctrl+Backspace uses the terminal's
  distinct word-delete input where available. Alt+Backspace works
  on the Linux console and in graphical terminals.
- Click a tab or footer hint to use it. In the text, click to place the
  cursor, drag to select, right click to paste, and use the wheel to scroll.

## Custom keys

Put shared bindings in `$XDG_CONFIG_HOME/tamlinux/keys/tam-edit.keys` or
`~/.config/tamlinux/keys/tam-edit.keys`. For example, start with
`include standard`, then add `bind tam-edit F6 toggle-ruler`.
The last definition of a key wins. Explicit shared key and action files
take precedence over legacy `[bindings]` in `settings.ini`.
Existing Micro action names, command bindings, and editor `bind` and
`unbind` commands continue to work in the legacy section.

Choose Reload Keys in Commands or run `tam-keys reload tam-edit` to update
a running editor. Invalid shared key files leave the last good bindings active.

`tam-edit --binds` prints the keys in effect, including your own, one per
line: context, key, action and title, separated by tabs. It covers the
editor's keys, not the keys of its prompts or the mouse.
