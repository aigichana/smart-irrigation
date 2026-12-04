# ESP-IDF setup (Windows)

1. Install the VS Code extension:
   `code --install-extension espressif.esp-idf-extension`
2. In VS Code: `Ctrl+Shift+P` → **ESP-IDF: Configure ESP-IDF Extension**
   (or **Open ESP-IDF Installation Manager** in newer versions).
3. Choose **Express / Easy installation**, select the latest **stable**
   release (v5.3 or newer), and keep the default install path `C:\Espressif`.
   The download is a few GB and takes 20–40 minutes.
4. Verify it: `Ctrl+Shift+P` → **ESP-IDF: Open ESP-IDF Terminal**, then run:
   ```
   idf.py --version
   ```
5. Build a sample project to confirm the toolchain works:
   `Ctrl+Shift+P` → **ESP-IDF: Show Examples Projects** → `get-started/hello_world`
   → create it in a scratch folder → click **Build** (the cylinder icon in the status bar).

Alternative without VS Code: `winget install Espressif.eim`, then run
**ESP-IDF Installation Manager** from the Start menu and choose Easy installation.

## When the hardware arrives

- Install the USB-UART driver for your board: **CP210x** (Silicon Labs)
  or **CH340** (WCH), depending on the chip next to the USB port.
- The board then shows up as a `COMx` port in Device Manager. Select it in
  the VS Code status bar and use **Build, Flash and Monitor**.
