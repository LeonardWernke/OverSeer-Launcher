# Contributing

## Test a board
This helps most. Make a backup first (the web installer offers it), install OverSeer, and fill in the [board test form](https://github.com/LeonardWernke/OverSeer-Launcher/issues/new?template=board-test.yml). "It does not start" is a useful result too.

## Report a problem
Use the [problem form](https://github.com/LeonardWernke/OverSeer-Launcher/issues/new?template=problem.yml). Remove passwords, PINs, tokens and codes from logs and pictures. Security holes: see [SECURITY.md](SECURITY.md).

## Change the code
1. For something large, open an issue first.
2. Build it: [Building](docs/BUILD_INSTRUCTIONS.md).
3. Run `python scripts/host_tests.py`. After a change to a web page also run `python scripts/build_web_page.py`.
4. Say in the pull request what you tested on a real board, and what not.

By contributing you agree that your work is under the [MIT license](LICENSE). Do not copy code without a license, or under one that does not allow it, and name the source in [THIRD_PARTY.md](THIRD_PARTY.md).

## Rules for every interface
The board, the web page, the installer and `tools/app_screen.html` look and work the same.

- **Colours** come from the four themes in `firmware/ui/app_ui.c`. Text has a contrast of at least 4.5:1, borders of web controls 3:1.
- **Look:** square corners, `//` before headings, one filled button for the main action, red only for what cannot be undone.
- **Words:** the same name for the same thing everywhere. Short, plain, no colour as the only sign.
- **Size:** at least 44 pixels for web buttons.
- **Keyboard:** everything on the web pages works with Tab and Enter, with a visible frame. On the board every button can be reached with **BOOT**.
- **Screen readers:** each field and button has a name, and results are announced (`role="status"`).
- **Motion** stops if the system asks for less.
