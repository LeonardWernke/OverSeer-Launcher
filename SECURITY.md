# Security

## Report a problem
Please do not open a public issue for a security hole. Use **Security > Report a vulnerability** on the GitHub page of this project. If that button is missing, open an issue that says only that you found a security problem, without details, and you get a private way.

Helpful: the version (**Settings > Advanced > System info**), the board, the steps, and what an attacker gains. Remove Wi-Fi passwords, PINs, tokens and codes first. Never send a flash backup: it can hold all of them.

## Supported version
Only the [latest release](https://github.com/LeonardWernke/OverSeer-Launcher/releases/latest) gets fixes. This is a beta by volunteers, so there is no promised time for an answer.

## Known limits, not holes
- Flash encryption and Secure Boot are off. Whoever holds the board can read its memory. The [secrets vault](docs/SECURITY_MODEL.md#secrets-vault) helps and is experimental.
- An installed app has full access to the board.
- The certificate of the web page is self-signed.

More: [Security model](docs/SECURITY_MODEL.md) and [Known issues](docs/KNOWN_ISSUES.md).
