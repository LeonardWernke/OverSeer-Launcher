# Third-party notices

OverSeer is [MIT](LICENSE). These parts in the repository or the firmware come from others and keep their own license.

| Part | Where | License |
| :--- | :--- | :--- |
| Board pins from [bmorcelli/Launcher](https://github.com/bmorcelli/Launcher) | `hardware/boards.c` | MIT, text below |
| [Montserrat](https://github.com/JulietaUla/Montserrat) and [Font Awesome 5 Free](https://fontawesome.com) symbols | `firmware/ui/fonts` | SIL Open Font License 1.1 |
| [WireGuard for lwIP](https://github.com/smartalock/wireguard-lwip) by Daniel Hope, in the version of [esphome-libs/wireguard](https://github.com/esphome-libs/wireguard) | `components/wireguard` | BSD 3-Clause, `components/wireguard/LICENSE` |
| X25519 from [trombik/esp_wireguard](https://github.com/trombik/esp_wireguard) | `components/wireguard/refc` | MIT, text next to it |
| [EFF short word list](https://www.eff.org/dice) | `firmware/core/vault/vault_words.h` | CC BY 3.0 US |
| [esptool-js](https://github.com/espressif/esptool-js) | `site/vendor` | `site/vendor/esptool-LICENSE.txt` |
| [marked](https://github.com/markedjs/marked) | `site/vendor` | `site/vendor/marked-LICENSE.txt` |
| [LVGL](https://github.com/lvgl/lvgl) | downloaded by the build, in the firmware | MIT |
| [ESP-IDF](https://github.com/espressif/esp-idf) with its libraries | downloaded by the build, in the firmware | Apache 2.0 and others, see its documentation |

Apps that you install with OverSeer are not part of it and have licenses of their own.

## bmorcelli/Launcher

MIT License

Copyright (c) 2023 shikarunochi

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
