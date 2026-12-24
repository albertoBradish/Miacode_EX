# App Icon Assets

Miacode EX keeps the original MiaCode artwork and adds an EX badge at the lower right. The unbadged reference is the upstream `resources/icons/app.png` at commit `865c75855`. Keep the badge consistent in the PNG, Windows ICO and macOS ICNS files.

Canonical source asset:

- `resources/icons/app.png`

Windows executable icon:

- `resources/icons/app.ico`

macOS bundle icon:

- `resources/icons/app.icns`

Build behavior:

- `app.png` is embedded into the Qt resource system and used as the runtime window icon.
- If `app.ico` exists, CMake embeds it into `MiaCode.exe` on Windows.
- If `app.icns` exists, CMake copies it into `MiaCode.app/Contents/Resources` and registers it as the bundle icon on macOS.
- If `app.ico` does not exist, build still succeeds with the default executable icon.
