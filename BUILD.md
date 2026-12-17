# Dynamic String Distributor multilingual patch 1.1.0

This is an unofficial build of Dynamic String Distributor 1.5.2 by SkyHorizon.
EvilCreator added optional game-language directories and typed translation sets on 2026-12-16.
The upstream base is https://github.com/SkyHorizon3/SSE-Dynamic-String-Distributor/commit/4c5183175c7ecbfae23fdc8d3c4579487a8a0b1a .
See LICENSE for GPL v3 and docs/modules/ROOT/pages/index.adoc for usage.
The plugin and Windows file versions remain those of the upstream project.
The line "Translation sets: full/light (patch 1.1.0)" in the DSD log identifies the new code path.

## Build on Windows x64

Use Visual Studio 2026 with C++ desktop tools, CMake and a bootstrapped Microsoft vcpkg Git checkout with access to the baseline in vcpkg.json. Use a short writable build path.

In a Developer PowerShell session from this source directory, adjust the vcpkg path as needed.

```powershell
$env:VCPKG_ROOT = 'C:\vcpkg'
cmake --preset ALL -B release -DVCPKG_FEATURE_FLAGS= "-DVCPKG_INSTALLED_DIR=$PWD/installed" "-DMERGEMAPPER_INCLUDE_DIRS:PATH=$PWD/installed/x64-windows-static-md/include"
cmake --build release --config Release --target DynamicStringDistributor
cl /nologo /std:c++latest /EHsc /W4 /WX /utf-8 /Iinclude tests/TranslationFiles.cpp /Fe:selection.exe
.\selection.exe
cl /nologo /std:c++latest /EHsc /W4 /WX /utf-8 /Iinclude /external:Iinstalled/x64-windows-static-md/include /external:W0 tests/TranslationSets.cpp /Fe:sets.exe
.\sets.exe
```

The overlay ports and vcpkg.json specify the dependency revisions. The installable archive uses release/Release/DynamicStringDistributor.dll under SKSE/Plugins. Keep the original DSD installed and let the patch win the DLL conflict. Preserve the original INI. The standalone tests exercise language selection and translation sets. Pass the DSD translation directory as an optional argument to sets.exe to compare legacy parsing.

Once an official DSD build with compatible support is installed, disable this DLL overlay and redeploy. Check which DLL wins. Keep your translation folders.
