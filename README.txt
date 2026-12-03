Enchantment Forge 1.4.0 - source code
==========================================

Enchantment Forge is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version. See LICENSE.txt.

Copyright (C) 2026 soliqt (Nexus Mods: https://www.nexusmods.com/profile/soliqt/mods)

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

Contents
--------
EnchantmentForge/Plugin/          C++ source and CMake project of the SKSE plugin
EnchantmentForge/SKSE/Plugins/    the data files shipped with the mod (INI files)
_skse_deps/commonlib17.cmake   shared CommonLibSSE-NG setup used by the CMake project
build.bat                 builds the plugin (see below)
LICENSE.txt               GNU General Public License v3

Third-party code
----------------
- SKSE Menu Framework header (https://github.com/Thiago099/SKSE-Menu-Framework-2-Example), MIT,
  in _skse_deps/skse-menu-framework/ with its LICENSE; SMFCompat.h there is soliqt's (GPL-3.0-or-later,
  like the rest of this source)
- CommonLibSSE NG (alandtse fork, https://github.com/alandtse/CommonLibVR)
  GPL-3.0-or-later WITH Modding Exception AND GPL-3.0 Linking Exception, commit 9955ae3b18dd0aedbebb58fa207a4b7180eb6d67
- DirectXTK headers (https://github.com/microsoft/DirectXTK), MIT, commit 861f3e7df437b50d1f28c964769329e9b23a50fb
- Dear ImGui (https://github.com/ocornut/imgui), MIT          | fetched by CMake at the
- spdlog (https://github.com/gabime/spdlog), MIT               | versions pinned in
- rapidcsv (https://github.com/d99kris/rapidcsv), BSD-3-Clause | Plugin/CMakeLists.txt
(Not every plugin uses all of them.)

Building
--------
Needs Visual Studio 2022 or newer (Desktop development with C++, includes CMake) and Git.

  git clone https://github.com/alandtse/CommonLibVR _skse_deps\commonlibsse-ng
  git -C _skse_deps\commonlibsse-ng checkout 9955ae3b18dd0aedbebb58fa207a4b7180eb6d67
  git -C _skse_deps\commonlibsse-ng submodule update --init --recursive
  git clone https://github.com/microsoft/DirectXTK _skse_deps\directxtk
  git -C _skse_deps\directxtk checkout 861f3e7df437b50d1f28c964769329e9b23a50fb

Then run build.bat from a "Developer Command Prompt for VS". The DLL ends up in
build\Release\ (and is copied to EnchantmentForge\SKSE\Plugins\).
