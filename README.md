# Tiny Rituals – electronics week

Your starter workspace for the Arduino Nano 33 BLE Sense.

## Setup (do this before Monday's class)

1. **Install VS Code** from <https://code.visualstudio.com>.
2. **Download `tiny-rituals-workspace.zip`** from the Monday page on Canvas and unzip it.
   - **macOS:** double-click the zip.
   - **Windows:** right-click the zip and choose **Extract All**. (Opening the zip without extracting it won't work.)

   Move the unzipped folder somewhere easy to find, such as **Documents**.
3. In VS Code, choose **File › Open Folder** and select the unzipped `tiny-rituals-workspace` folder.
4. When VS Code asks, **install the recommended extensions** (PlatformIO is the one you need).
5. **Wait for PlatformIO to finish** setting up. You're ready when the ant icon appears in the left sidebar. This can take several minutes.
6. Click **Build** (the ✓ tick in the blue/purple bar at the bottom of VS Code). The first build downloads the tools, so **leave the laptop plugged in, open and awake** until you see `SUCCESS`. Yellow warnings are normal.
7. **Find out which board you have:**
   - Plug in the board with a USB cable.
   - In the bottom bar, click the environment picker (it says `Default` or `env:rev2`) and choose **`env:boardcheck`**.
   - Click **Upload** (the → arrow), then open the **Serial Monitor** (the plug icon).
   - It will say something like *"You have a Rev2 board. Choose env:rev2 in the PlatformIO toolbar."* Switch to that environment and click **Upload** again. Tilt the board!

Your own code lives in `src/main.cpp`. The `examples/` folder has small sketches for Wednesday: copy one into `src/main.cpp` to try it.

## BRIAN e-nose over BLE

Power the e-nose separately; no signal wires to the Nano are needed. Select
`env:brian`, upload, and open the Serial Monitor at 115200 baud. The Nano scans
for `Brian-XXXXXX` (or `BRIAN`), connects, and prints decoded gas and
environment frames, normally every five seconds. This separate environment
leaves the tilt sketch unchanged. Disconnect other BLE clients if BRIAN is
already connected.

The receiver expects BRIAN firmware with version 1 binary frames. If it connects
but receives nothing, check BRIAN's Serial Monitor for MTU warnings: the gas
frame requires an ATT MTU of at least 61. The receiver requests 64. You can
change `NO_DATA_WARNING` in `src/brian.cpp` to adjust the warning timeout.

## If something goes wrong

- **Nothing happens when you plug in the board.** Some USB cables only charge and can't carry data. Try another cable.
- **Upload says it can't find the board.** Quickly **double-tap the white reset button** on the board. The orange light starts to pulse slowly (bootloader mode). Then click Upload again.
- **Windows asks to install a driver** or allow a device. Say yes / Install. If Windows still doesn't see the board, unplug it, plug it back in, and try the double-tap again.
- **Serial Monitor shows nothing or gibberish.** Close it, press reset once, and open it again. It should be set to 115200.
- Still stuck? Ask a teacher. That's what we're here for.
