# Enchantment Forge — C++ ImGui Plugin: Build Guide

## Architecture Overview

```
Plugin/
├── src/
│   ├── main.cpp                  ← SKSE plugin entry, messaging, task registration
│   ├── UI/ForgeWindow.cpp        ← ImGui render callback (the actual window)
│   ├── State/ForgeState.cpp      ← Shared singleton data model
│   ├── Hotkey/HotkeyManager.cpp  ← = key input sink (DIK 0x0D)
│   └── Papyrus/PapyrusBridge.cpp ← Writes GlobalVars, triggers Papyrus forge
├── include/
│   ├── SKSEMenuFramework.h       ← Runtime DLL header (load-time binding)
│   ├── State/ForgeState.h
│   ├── UI/ForgeWindow.h
│   ├── Hotkey/HotkeyManager.h
│   └── Papyrus/PapyrusBridge.h
├── CMakeLists.txt
└── BuildPlugin.bat               ← One-click build + auto-deploy to MO2
```

## How the = Key Works
- `HotkeyManager` registers a `BSTEventSink<RE::InputEvent*>` with `BSInputDeviceManager`.
- It listens for DirectInput keycode **`0x0D` (DIK_EQUALS)**.
- On key-down it calls `ForgeState::menuOpen.fetch_xor(1)` — a lock-free atomic toggle.
- The ImGui `ForgeWindow::Render()` callback returns immediately if `menuOpen == false`.

## How the UI ↔ Papyrus Bridge Works
1. **UI thread** writes effect labels + magnitudes into `ForgeState` (no game API calls).
2. **Per-frame PollAndDispatch()** (game main thread) reads `ForgeState.pendingForge`.
3. It sets `EF_Global_Slot*_FormID`, `EF_Global_Slot*_Magnitude`, `EF_Global_MaxCharge` **GlobalVariables** in the ESP.
4. It sets `EF_Global_PendingForge = 1`.
5. **Papyrus** `EF_ControllerQuestScript.OnUpdate()` picks this up within 1 second and calls `ObjectReference.CreateEnchantment`.
6. Result: the item lands in your inventory with a fully dynamic SKSE enchantment.

---

## Step 1: Complete Visual Studio Install
In Visual Studio Installer, make sure these are checked under **"Desktop development with C++"**:
- ✅ `MSVC v143 – VS 2022 C++ x64/x86 build tools (Latest)`
- ✅ `Windows 11 SDK`
- ✅ **`C++ CMake tools for Windows`** ← CRITICAL

## Step 2: Install Git for Windows
The build script uses `git clone` to download vcpkg and CommonLibSSE-NG.
Download and install from: https://git-scm.com/download/win

## Step 3: Run the Build
Double-click `Plugin/BuildPlugin.bat`.

It will automatically:
1. Find cmake.exe inside your VS 2022 install.
2. Bootstrap **vcpkg** (Microsoft's C++ package manager).
3. Download **CommonLibSSE-NG** (SSE 1.5.97 SKSE bridge library).
4. Compile the entire plugin in Release/x64 mode.
5. **Auto-copy `EnchantmentForge.dll` to `C:\Modding\MO2\mods\Enchantment Forge\SKSE\Plugins\`**.

## Step 4: In-Game
1. Press `=` to open the Enchantment Forge window (draggable anywhere on screen).
2. Click **"Use Equipped Weapon"** or **"Use Equipped Armor"** to set your base item.
3. Select a slot card → pick a category → click an effect → adjust the magnitude slider.
4. Repeat for up to 5 slots.
5. Hit **`>>> FORGE ENCHANTED ITEM <<<`** — item lands in your inventory within 1 second.

---

> [!NOTE]
> The first build takes 10–20 minutes because vcpkg downloads and compiles
> CommonLibSSE-NG from source. Subsequent builds are a few seconds.
