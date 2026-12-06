
# SoundBalance

[![Download EXE](https://img.shields.io/github/v/release/tyrooooooo/SoundBalance?label=Download%20EXE&style=for-the-badge&color=1B5E20)](https://github.com/tyrooooooo/SoundBalance/releases/latest/download/SoundBalance.exe)

> [!IMPORTANT]
> **Windows blocked `SoundBalance.exe` or won't open it?**
> Because the release binary isn't code-signed yet, Windows may flag downloads from GitHub:
> - **SmartScreen ("Windows protected your PC"):** Click **More info** → **Run anyway**.
> - **File blocked by Windows:** Right-click `SoundBalance.exe` → **Properties** → check **Unblock** at the bottom of the **General** tab → **Apply** → **OK**.

A tiny Windows 11 system-tray slider to balance Left and Right audio—made for broken or uneven earphones where one side is quieter than the other.

Works system-wide on both Bluetooth and wired headphones without lowering your master volume.

<!-- Paste your screenshot right below this line on GitHub.com -->
<img width="606" height="325" alt="light-mode-soundbalance" src="https://github.com/user-attachments/assets/3b19f29c-f288-4a07-809e-818df64aeb32" />
<img width="602" height="330" alt="dark-mode-soundbalance" src="https://github.com/user-attachments/assets/c6109940-1302-41df-bb79-ab00e4a8314f" />


## How to Use

1. Download **[SoundBalance.exe](https://github.com/tyrooooooo/SoundBalance/releases/latest/download/SoundBalance.exe)** from the latest release.
2. Run `SoundBalance.exe` and click **OK** on the startup popup.
3. Click the headphone icon in your system tray to open the slider.
4. Drag the slider toward **Left** or **Right** until both ears sound equal:
   - Use **Left/Right arrow keys** or the **mouse wheel** for `1%` fine-tuning.
   - **Double-click** the slider (or press `0`) to reset to center.
   - **Hold down** the `Left` or `Right` label to solo that ear.

Your balance is saved per audio device, so plugging in different headphones automatically loads their own setting.

## Calibration & Quick Controls

- **Test button:** Plays soft mono pink noise so you can center the sound without being thrown off by stereo music. Double-click **Test** to alternate `Left` → `Right` → `Both`.
- **Headphone icon:** Click to temporarily turn balancing **Off** and hear your original audio. Middle-clicking the tray icon does the same thing.
- **Move window:** Drag the top header to place the popup anywhere on screen. Double-click the header to snap it back above the tray.

## Tray Right-Click Menu

- **Audio Graph:** Optional subtle live visualizer (*Off*, *Background Horizon*, *Track L/R Glow*, or *Thumb Beat Halo*).
- **Start with Windows:** Launch automatically on login.
- **Exit:** Closes the app and resets audio back to equal.

## Build from Source

1. Install Visual Studio with the **Desktop development with C++** workload.
2. Double-click `build.bat`.
3. `SoundBalance.exe` will be compiled as a standalone executable in the root folder.
