# P05: Post-v1 extensions

- **Status:** 1.5.0 is done (2026-12-25); Fred tried it. The optional
  extensions are deferred until Fred chooses a direction. Grapheme clusters landed in
  1.3.0, and drag to select in 1.4.0.
- **Versions:** 1.3.0+; the optional extensions have none yet

## Goal

Track optional post-v1 extension ideas from the original migration
roadmap until Fred decides whether any should be built.

## Versions

- **1.5.0, right click pastes.** Approved by Fred, 2026-12-25.
  - **Why:** `tam-edit` asks the terminal for the mouse, so it gets the right
    click, and today it ignores it. At a prompt in `tam-balm` a right click
    pastes, so here it should too. Do not use the middle button for
    anything: it is hard to press on many mice.
  - **Work:** in `src/mouse.c`, a plain right press runs the `paste` action,
    the one behind Ctrl+V. It pastes at the text cursor and does not move
    it to the pointer, replaces a selection, and in another split pastes at
    that split's cursor. With a prompt open it pastes into the prompt
    (`prompt_paste_text`). On the tab bar it does nothing. Add it to the
    mouse list in `src/actions.c` and to `arch/tam-edit.md`.
  - **What it pastes:** what Ctrl+V does: text copied in `tam-edit`, or the
    desktop's clipboard. It cannot be text marked in `tam-balm`, which no
    program can read; Shift+right click or Ctrl+Shift+V pastes that.
  - **Traps:** the press code clears `mark` and may change the split before
    it looks at the button. A read-only buffer must stay unchanged. Dragging
    and letting go of the right button must do nothing.
  - **Tests:** in `tests/test_mouse.c`, each case above, and one paste for
    one click. In `tests/test_pty_smoke.lua`, copy, right click, save, and
    compare the file.
  - **Done when:** those, `make test`, `make test-asan`, `make test-pty` and
    `make check-deps` pass.

- **Optional extensions (deferred):**
  - Plugin path (embedded Lua or a C plugin ABI, or no scripting).
  - Embedded terminal pane / VT parser.
  - Diff view and linter integration.
  - Terminfo reader for unusual terminals if ANSI/xterm proves
    insufficient.
  - Full grapheme-cluster segmentation and emoji sequences.

## Shared terminal interface (1.6.0)

`libtam-tui` supplies the shared screen, tabs, split lines, footer,
commands, Guide and prompts. The editor draws its themed document cells
into that frame and keeps its undo, cursor and syntax state.
Shared key files reload during editing and override legacy INI bindings.
See [keybindings](../keys/keybindings.md) for the tab and cursor migration.

## Acceptance

1.5.0: above. The others: defined per extension if and when Fred
authorizes it.

## Dependencies

Must preserve libc-only runtime linkage (`make check-deps`).

## Risks

Scope creep into areas already served by dedicated Tamlinux tools
(`tam-knox` for diffs, `tam-last` for terminals).

## Open points

- Plugin path after v1, terminfo necessity, and whether `tam_regex` ever
  needs backreferences or lookaround.
