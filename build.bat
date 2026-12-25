@echo off
setlocal enabledelayedexpansion
title ReFix LAN - Proxy Build Script

if not exist "%~dp0build" mkdir "%~dp0build"
cd /d "%~dp0"

echo [*] Initializing MSVC x64 Build Environment...

:: Check if cl.exe and ml64.exe are already initialized in PATH
where cl >nul 2>&1
if %ERRORLEVEL% equ 0 (
    where ml64 >nul 2>&1
    if %ERRORLEVEL% equ 0 goto COMPILE
)

:: Auto-detect vcvars64.bat across standard Visual Studio installations
set "VCVARS="
if exist "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

if defined VCVARS (
    echo [*] Found VC environment: "!VCVARS!"
    call "!VCVARS!" >nul 2>&1
) else (
    echo [WARNING] vcvars64.bat not found automatically. Attempting to build using current PATH...
)

:COMPILE
echo [*] Assembling forwarding tables with MASM x64...
ml64 /c /nologo /Fobuild\winmm_fwd.obj src\winmm_fwd.asm
if %ERRORLEVEL% neq 0 ( echo [!] Error assembling winmm_fwd.asm & exit /b 1 )

ml64 /c /nologo /Fobuild\winhttp_fwd.obj src\winhttp_fwd.asm
if %ERRORLEVEL% neq 0 ( echo [!] Error assembling winhttp_fwd.asm & exit /b 1 )

ml64 /c /nologo /Fobuild\eos_fwd.obj src\eos_fwd.asm
if %ERRORLEVEL% neq 0 ( echo [!] Error assembling eos_fwd.asm & exit /b 1 )

ml64 /c /nologo /Fobuild\steam_fwd.obj src\steam_fwd.asm
if %ERRORLEVEL% neq 0 ( echo [!] Error assembling steam_fwd.asm & exit /b 1 )

echo [*] Building winmm.dll proxy...
cl /nologo /O2 /EHsc /LD /Fobuild\ src\winmm_proxy.cpp src\server_browser_gui.cpp build\winmm_fwd.obj /Febuild\winmm.dll user32.lib kernel32.lib advapi32.lib comctl32.lib /link /DEF:src\winmm_proxy.def
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling winmm.dll & exit /b 1 )

echo [*] Building winhttp.dll proxy...
rc /nologo /fobuild\winhttp.res src\winhttp.rc
cl /nologo /O2 /EHsc /LD /Fobuild\ src\winhttp_proxy.cpp build\winhttp_fwd.obj build\winhttp.res /Febuild\winhttp.dll user32.lib kernel32.lib advapi32.lib ole32.lib oleaut32.lib /link /DEF:src\winhttp_proxy.def
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling winhttp.dll & exit /b 1 )

if "%ENABLE_EOS_LEGACY%"=="1" (
    echo [*] Building legacy EOSSDK-Win64-Shipping.dll proxy...
    cl /nologo /O2 /EHsc /LD /Fobuild\ src\eos_proxy.cpp src\upnp_firewall.cpp build\eos_fwd.obj /Febuild\EOSSDK-Win64-Shipping.dll user32.lib kernel32.lib advapi32.lib ws2_32.lib wininet.lib ole32.lib oleaut32.lib /link /DEF:src\eos_proxy.def
) else (
    echo [*] Building EOSSDK-Win64-Shipping.dll and RedboneEOS.dll [ReFix EOS v3 emulator]...
    cl /nologo /O2 /Zi /EHsc /std:c++17 /DEOS_MONOLITHIC=1 /Fobuild\ /Isrc /Isrc\lan_core /Isrc\eossdk /Isrc\include /Isrc\include\steam src\eossdk\eos_module.cpp src\eossdk\core\refix_common.cpp src\eossdk\core\refix_config.cpp src\eossdk\core\refix_log.cpp src\eossdk\core\refix_hash.cpp src\eossdk\core\eos_ids.cpp src\eossdk\core\eos_identity.cpp src\eossdk\core\eos_dispatch.cpp src\eossdk\core\lobby_model.cpp src\eossdk\core\eos_online.cpp src\eossdk\net\refix_transport.cpp src\eossdk\net\lobby_directory.cpp src\eossdk\net\steam_backend.cpp src\eossdk\api\eos_api_platform.cpp src\eossdk\api\eos_api_connect.cpp src\eossdk\api\eos_api_user.cpp src\eossdk\api\eos_api_presence.cpp src\eossdk\api\eos_api_lobby.cpp src\eossdk\api\eos_api_sessions.cpp src\eossdk\api\eos_api_p2p.cpp src\eossdk\api\eos_api_storage.cpp src\eossdk\api\eos_api_anticheat.cpp src\eossdk\api\eos_api_ecom.cpp src\eossdk\api\eos_api_rtc.cpp src\eossdk\api\eos_api_kws.cpp src\eossdk\api\eos_api_passthrough.cpp src\eossdk\core\eos_registry_redirect.cpp src\minhook\buffer.c src\minhook\hook.c src\minhook\trampoline.c src\minhook\hde\hde64.c src\lan_core\refix_lan_firewall.cpp /LD build\eos_fwd.obj /Febuild\EOSSDK-Win64-Shipping.dll /Fdbuild\eos.pdb user32.lib kernel32.lib advapi32.lib ws2_32.lib iphlpapi.lib ole32.lib oleaut32.lib version.lib /link /DEF:src\eos_proxy.def /DEBUG /MAP:build\eos.map
)
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling EOSSDK-Win64-Shipping.dll & exit /b 1 )
copy /Y build\EOSSDK-Win64-Shipping.dll build\RedboneEOS.dll >nul

set "PLAYFAB_SRC=src\playfab\pf_transport.cpp src\playfab\pf_http.cpp src\playfab\pf_emu.cpp"
set "LAN_CORE_SRC=src\lan_core\refix_lan_firewall.cpp src\lan_core\refix_lan_transport.cpp src\lan_core\refix_lan_core.cpp"
set "IL2CPP_SRC=src\refix_il2cpp.cpp src\refix_il2cpp_scene.cpp src\refix_pa_offline.cpp src\refix_il2cpp_logfwd.cpp src\refix_pa_backend.cpp src\refix_pa_services.cpp src\refix_pa_gql.cpp src\refix_pa_rooms.cpp src\refix_pa_relay.cpp"
set "UNREAL_SRC=src\unreal_detect.cpp src\unreal_steam_emu.cpp src\refix_mono.cpp src\steam_gc_emu.cpp src\gc\gc_relay.cpp src\gc\lan_rooms.cpp src\csgo_operation_patch.cpp src\network\fault_injector.cpp src\network\message_tracker.cpp !LAN_CORE_SRC! src\generated\iface_registry.cpp src\generated\iface_gameserver.cpp src\generated\iface_client.cpp src\generated\iface_user.cpp src\generated\iface_friends.cpp src\generated\iface_utils.cpp src\generated\iface_matchmaking.cpp src\generated\iface_networking.cpp src\generated\iface_userstats.cpp src\generated\iface_apps.cpp src\generated\iface_remotestorage.cpp src\generated\iface_ugc.cpp src\generated\iface_http.cpp src\generated\iface_screenshots.cpp src\generated\iface_controller.cpp src\generated\iface_input.cpp src\generated\flat_dispatch.cpp src\csgo_schema.cpp src\keyvalue.cpp src\source_main_thread_queue.cpp"
set "OVERLAY_SRC=src\overlay\blu_license.cpp src\overlay\blu_activation.cpp src\overlay\overlay_ui_blu.cpp src\overlay\refix_overlay.cpp src\overlay\overlay_app.cpp src\overlay\overlay_i18n.cpp src\overlay\overlay_ui_main.cpp src\overlay\overlay_ui_profile.cpp src\overlay\overlay_ui_web.cpp src\overlay\overlay_ui_import.cpp src\overlay\overlay_ui_mods.cpp src\overlay\csgo\csgo_item_icons.cpp src\overlay\csgo\csgo_market_ui.cpp src\overlay\csgo\csgo_server_ui.cpp src\overlay\csgo\csgo_lan_card.cpp src\overlay\csgo\csgo_overlay_module.cpp src\overlay\overlay_web.cpp src\overlay\overlay_gamepad.cpp src\overlay\overlay_sound.cpp src\overlay\overlay_host.cpp src\overlay\overlay_theme.cpp src\overlay\presence_net.cpp src\overlay\profile_store.cpp src\overlay\achievements.cpp src\overlay\overlay_settings.cpp src\overlay\overlay_ini_editor.cpp src\overlay\overlay_ui_settings.cpp src\overlay\overlay_ui_friends.cpp src\overlay\app_names.cpp src\overlay\profile_sync.cpp src\overlay\profile_sync_package.cpp src\overlay\cloud_account.cpp src\overlay\overlay_ui_achievements.cpp src\overlay\avatar_image.cpp src\overlay\save_swap.cpp src\overlay\steam_overlay_block.cpp src\overlay\nvidia_reflex_block.cpp src\overlay\overlay_sound_wav.cpp src\overlay\overlay_sound_synth.cpp src\overlay\overlay_sound_fun.cpp src\overlay\overlay_sound_packs.cpp src\overlay\overlay_ui_settings_sound.cpp src\overlay\overlay_appearance.cpp src\overlay\overlay_appearance_store.cpp src\overlay\overlay_decor.cpp src\overlay\overlay_color_presets.cpp src\overlay\styles\*.cpp src\overlay\overlay_ui_appearance.cpp src\imgui\imgui.cpp src\imgui\imgui_draw.cpp src\imgui\imgui_widgets.cpp src\imgui\imgui_tables.cpp src\imgui\imgui_impl_win32.cpp src\imgui\imgui_impl_dx11.cpp"
set "MODS_SRC=src\mods\mod_manifest.cpp src\mods\mod_signature.cpp src\mods\mod_package.cpp src\mods\mod_trust_store.cpp src\mods\mod_scheduler.cpp src\mods\sandbox_wasm.cpp src\mods\native_host.cpp src\mods\patch_engine.cpp src\mods\privacy_gate.cpp src\mods\mod_host.cpp src\mods\adapters\engine\engine_adapter.cpp src\mods\adapters\protocol\protocol_adapter.cpp src\mods\crypto\monocypher.c src\mods\crypto\monocypher-ed25519.c src\mods\miniz\miniz.c src\mods\wasm3\m3_bind.c src\mods\wasm3\m3_code.c src\mods\wasm3\m3_compile.c src\mods\wasm3\m3_core.c src\mods\wasm3\m3_env.c src\mods\wasm3\m3_exec.c src\mods\wasm3\m3_function.c src\mods\wasm3\m3_info.c src\mods\wasm3\m3_module.c src\mods\wasm3\m3_parse.c src\mods\wasm3\m3_validate.c src\mods\wasm3\m3_xxh64.c src\econ\econ_schema.cpp src\econ\inventory_store.cpp src\engine\panorama\panorama_adapter.cpp src\engine\source\source_engine.cpp src\entitlements\entitlements_store.cpp src\entitlements\xstore_hook.cpp src\gc\gc_core.cpp src\overlay\game_actions\overlay_actions.cpp src\overlay\game_actions\mod_panels.cpp src\overlay\game_actions\builtin_modules.cpp src\mods\game_scope.cpp src\refix_services.cpp"
:: Overlay DLLs are delay-loaded: the import table the game loader resolves gains nothing new.
set "OVERLAY_LIBS=d3d11.lib dcomp.lib d3dcompiler.lib shell32.lib ole32.lib dwmapi.lib gdi32.lib imm32.lib hid.lib setupapi.lib winmm.lib winhttp.lib crypt32.lib src\webview2\x64\WebView2LoaderStatic.lib delayimp.lib"
set "OVERLAY_DELAYLOAD=/DELAYLOAD:d3d11.dll /DELAYLOAD:dcomp.dll /DELAYLOAD:d3dcompiler_47.dll /DELAYLOAD:shell32.dll /DELAYLOAD:ole32.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:gdi32.dll /DELAYLOAD:imm32.dll /DELAYLOAD:hid.dll /DELAYLOAD:setupapi.dll /DELAYLOAD:winmm.dll /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll"

echo [*] Building steam_api64.dll proxy (production)...
cl /nologo /O2 /Zi /FS /EHsc /std:c++17 /utf-8 /Zc:preprocessor /DREFIX_LAN_EDITION=1 /DREFIX_STEAM_LINK=1 /LD /Fobuild\ /Ithird_party /Isrc /Isrc\lan_core /Isrc\include /Isrc\include\steam /Isrc\mods /Isrc\mods\crypto /Isrc\mods\miniz /Isrc\mods\wasm3 src\steam_proxy.cpp src\steam_link\steam_link.cpp src\steam_link\eos_tunnel.cpp src\refix_module_dedupe.cpp src\refix_multi_instance.cpp src\refix_crash_log.cpp src\refix_portable_com.cpp src\steam_sockets_flat.cpp !UNREAL_SRC! !OVERLAY_SRC! !MODS_SRC! !IL2CPP_SRC! !PLAYFAB_SRC! src\photon\pn_proto18.cpp src\photon\pn_enet.cpp src\photon\pn_server.cpp src\photon\pn_fusion.cpp src\photon\pn_quantum.cpp src\photon\pn_shared.cpp src\photon\pn_crypto.cpp src\photon\pn_dns.cpp src\photon\pn_p2p.cpp src\photon\pn_lan_backend.cpp src\steam_p2p_hook.cpp src\upnp_firewall.cpp src\network\network_mode.cpp src\providers\provider_factory.cpp src\steam_network_compat.cpp src\minhook\buffer.c src\minhook\hook.c src\minhook\trampoline.c src\minhook\hde\hde64.c build\steam_fwd.obj /Febuild\steam_api64.dll /Fdbuild\steam_api64.pdb user32.lib kernel32.lib ws2_32.lib iphlpapi.lib ole32.lib oleaut32.lib advapi32.lib !OVERLAY_LIBS! /link /DEF:src\steam_api64.def /DEBUG /MAP:build\steam_api64.map !OVERLAY_DELAYLOAD!
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling steam_api64.dll & exit /b 1 )

echo [*] Building pure ReFix LAN steam_api64.dll (no ReFix Online)...
if not exist build_lan_pure mkdir build_lan_pure
cl /nologo /O2 /Zi /FS /EHsc /std:c++17 /utf-8 /Zc:preprocessor /DREFIX_LAN_EDITION=1 /DREFIX_STEAM_LINK=0 /LD /Fobuild_lan_pure\ /Ithird_party /Isrc /Isrc\lan_core /Isrc\include /Isrc\include\steam /Isrc\mods /Isrc\mods\crypto /Isrc\mods\miniz /Isrc\mods\wasm3 src\steam_proxy.cpp src\refix_module_dedupe.cpp src\refix_multi_instance.cpp src\refix_crash_log.cpp src\refix_portable_com.cpp src\steam_sockets_flat.cpp !UNREAL_SRC! !OVERLAY_SRC! !MODS_SRC! !IL2CPP_SRC! !PLAYFAB_SRC! src\photon\pn_proto18.cpp src\photon\pn_enet.cpp src\photon\pn_server.cpp src\photon\pn_fusion.cpp src\photon\pn_quantum.cpp src\photon\pn_shared.cpp src\photon\pn_crypto.cpp src\photon\pn_dns.cpp src\photon\pn_p2p.cpp src\photon\pn_lan_backend.cpp src\steam_p2p_hook.cpp src\upnp_firewall.cpp src\network\network_mode.cpp src\providers\provider_factory.cpp src\steam_network_compat.cpp src\minhook\buffer.c src\minhook\hook.c src\minhook\trampoline.c src\minhook\hde\hde64.c build\steam_fwd.obj /Febuild_lan_pure\steam_api64.dll /Fdbuild_lan_pure\steam_api64.pdb user32.lib kernel32.lib ws2_32.lib iphlpapi.lib ole32.lib oleaut32.lib advapi32.lib !OVERLAY_LIBS! /link /DEF:src\steam_api64.def /DEBUG /MAP:build_lan_pure\steam_api64.map !OVERLAY_DELAYLOAD!
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling pure ReFix LAN steam_api64.dll & exit /b 1 )
echo [*] Building refix_steamhost64.exe (ReFix Online Steam bridge helper)...
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /Fobuild\ src\steam_link\steam_host.cpp /Febuild\refix_steamhost64.exe /link /SUBSYSTEM:WINDOWS
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling refix_steamhost64.exe & exit /b 1 )

echo [*] Building refix_eoshost64.exe (ReFix Online BYO EOS tunnel helper)...
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /Isrc /Isrc\eossdk\sdk /Fobuild\ src\steam_link\eos_host.cpp /Febuild\refix_eoshost64.exe ws2_32.lib shell32.lib /link /SUBSYSTEM:WINDOWS
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling refix_eoshost64.exe & exit /b 1 )

echo [*] Building refix_eac_bypass.exe (EAC launcher shim)...
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /Fobuild\ tools\eac_bypass\main.cpp /Febuild\refix_eac_bypass.exe user32.lib /link /SUBSYSTEM:WINDOWS
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling refix_eac_bypass.exe & exit /b 1 )

echo.
echo ====================================================================
echo [OK] All ReFix DLL proxies successfully built in build\
echo   - build\winmm.dll
echo   - build\winhttp.dll
echo   - build\EOSSDK-Win64-Shipping.dll
echo   - build\RedboneEOS.dll
echo   - build\steam_api64.dll (Production - Clean EAT)
echo ====================================================================

:: Automatically synchronize freshly built binaries to bin/
if exist bin\ (
    if not exist bin\lan mkdir bin\lan
    copy /Y build\winmm.dll bin\winmm.dll >nul
    copy /Y build\winmm.dll bin\lan\winmm.dll >nul
    if exist bin\lan_offline copy /Y build\winmm.dll bin\lan_offline\winmm.dll >nul
    if exist bin\online copy /Y build\winmm.dll bin\online\winmm.dll >nul
    copy /Y build\winhttp.dll bin\winhttp.dll >nul
    copy /Y build\winhttp.dll bin\lan\winhttp.dll >nul
    if exist bin\lan_offline copy /Y build\winhttp.dll bin\lan_offline\winhttp.dll >nul
    if exist bin\online copy /Y build\winhttp.dll bin\online\winhttp.dll >nul
    copy /Y build\EOSSDK-Win64-Shipping.dll bin\lan\EOSSDK-Win64-Shipping.dll >nul
    copy /Y build\RedboneEOS.dll bin\lan\RedboneEOS.dll >nul
    if exist bin\lan_offline (
        copy /Y build\EOSSDK-Win64-Shipping.dll bin\lan_offline\EOSSDK-Win64-Shipping.dll >nul
        copy /Y build\RedboneEOS.dll bin\lan_offline\RedboneEOS.dll >nul
    )
    if exist bin\online (
        copy /Y build\EOSSDK-Win64-Shipping.dll bin\online\EOSSDK-Win64-Shipping.dll >nul
        copy /Y build\RedboneEOS.dll bin\online\RedboneEOS.dll >nul
    )
    copy /Y build\steam_api64.dll bin\lan\steam_api64.dll >nul
    copy /Y build\refix_steamhost64.exe bin\lan\refix_steamhost64.exe >nul
    copy /Y build\refix_eoshost64.exe bin\lan\refix_eoshost64.exe >nul
    if not exist bin\lan_offline mkdir bin\lan_offline
    copy /Y build_lan_pure\steam_api64.dll bin\lan_offline\steam_api64.dll >nul
    if exist bin\lan_offline\refix_steamhost64.exe del /F /Q bin\lan_offline\refix_steamhost64.exe >nul
    if exist bin\lan_offline\refix_steamlink64.dll del /F /Q bin\lan_offline\refix_steamlink64.dll >nul
    if exist bin\lan_offline\refix_eoshost64.exe del /F /Q bin\lan_offline\refix_eoshost64.exe >nul
    copy /Y build\refix_eac_bypass.exe bin\refix_eac_bypass.exe >nul
    copy /Y build\refix_eac_bypass.exe bin\lan\refix_eac_bypass.exe >nul
    if exist bin\lan_offline copy /Y build\refix_eac_bypass.exe bin\lan_offline\refix_eac_bypass.exe >nul
    if exist bin\online copy /Y build\refix_eac_bypass.exe bin\online\refix_eac_bypass.exe >nul
    copy /Y build\steam_api64.dll bin\steam_api64.dll >nul
    echo [OK] Synchronized ReFix Mixed binaries to bin\lan\ and ReFix LAN binaries to bin\lan_offline\ ^(ReFix Online: run build_online.bat^)
)

:: 32-bit ReFix LAN (bin\lan\x86\steam_api.dll) in a fresh cmd so vcvars32 does not mix with the x64 env
echo [*] Building ReFix LAN x86 (32-bit games)...
cmd /c ""%~dp0build_x86_lan.bat" <nul"
if %ERRORLEVEL% neq 0 ( echo [!] Error building ReFix LAN x86 & exit /b 1 )

echo [*] Building refixmod.exe (ReFix Mods CLI tool)...
cl /nologo /O2 /EHsc /std:c++17 /Isrc\mods /Isrc\mods\crypto /Isrc\mods\miniz /Fobuild\ tools\refixmod\main.cpp src\mods\mod_package.cpp src\mods\mod_manifest.cpp src\mods\mod_signature.cpp src\mods\crypto\monocypher.c src\mods\crypto\monocypher-ed25519.c src\mods\miniz\miniz.c Advapi32.lib /Febin\refixmod.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building refixmod.exe & exit /b 1 )
echo [OK] refixmod.exe built and placed in bin\
echo [*] Building test_sound_packs.exe ^(sound pack synthesis^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Fobuild\ tests\test_sound_packs.cpp src\overlay\overlay_sound_wav.cpp src\overlay\overlay_sound_synth.cpp src\overlay\overlay_sound_fun.cpp /Febin\test_sound_packs.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_sound_packs.exe & exit /b 1 )
bin\test_sound_packs.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_sound_packs failed & exit /b 1 )
echo [*] Building test_genuine_auth_ticket.exe ^(genuine auth ticket routing^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Fobuild\ tests\test_genuine_auth_ticket.cpp /Febin\test_genuine_auth_ticket.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_genuine_auth_ticket.exe & exit /b 1 )
bin\test_genuine_auth_ticket.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_genuine_auth_ticket failed & exit /b 1 )
echo [*] Building test_blu.exe ^(BLU licences^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_blu.cpp src\overlay\blu_license.cpp /Febin\test_blu.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_blu.exe & exit /b 1 )
bin\test_blu.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_blu failed & exit /b 1 )
echo [*] Building test_quantum_ticks.exe ^(Quantum tick verification^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_quantum_ticks.cpp src\photon\pn_quantum.cpp /Febin\test_quantum_ticks.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_quantum_ticks.exe & exit /b 1 )
bin\test_quantum_ticks.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_quantum_ticks failed & exit /b 1 )
echo [*] Building test_appearance.exe ^(overlay look: colours and styles^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Fobuild\ tests\test_appearance.cpp src\overlay\overlay_appearance.cpp src\overlay\overlay_appearance_store.cpp src\overlay\blu_license.cpp src\overlay\overlay_theme.cpp src\overlay\overlay_decor.cpp src\overlay\overlay_color_presets.cpp src\overlay\styles\*.cpp src\imgui\imgui.cpp src\imgui\imgui_draw.cpp src\imgui\imgui_widgets.cpp src\imgui\imgui_tables.cpp /Febin\test_appearance.exe /link user32.lib gdi32.lib
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_appearance.exe & exit /b 1 )
bin\test_appearance.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_appearance failed & exit /b 1 )
echo [*] Building test_photon_leave.exe ^(Photon LeaveRoom and voice room suffix^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_photon_leave.cpp src\photon\pn_server.cpp src\photon\pn_proto18.cpp src\photon\pn_crypto.cpp src\photon\pn_fusion.cpp src\photon\pn_quantum.cpp /Febin\test_photon_leave.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_photon_leave.exe & exit /b 1 )
bin\test_photon_leave.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_photon_leave failed & exit /b 1 )
echo [*] Building test_photon_auth_once.exe ^(Photon AuthOnce HTTP/InitV3^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_photon_auth_once.cpp src\photon\pn_server.cpp src\photon\pn_proto18.cpp src\photon\pn_crypto.cpp src\photon\pn_fusion.cpp src\photon\pn_quantum.cpp /Febin\test_photon_auth_once.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_photon_auth_once.exe & exit /b 1 )
bin\test_photon_auth_once.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_photon_auth_once failed & exit /b 1 )
echo [*] Building test_eos_ue5_session.exe ^(EOS UE 5.x lifecycle and IntegratedPlatform^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_eos_ue5_session.cpp /Febin\test_eos_ue5_session.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_eos_ue5_session.exe & exit /b 1 )
bin\test_eos_ue5_session.exe build\EOSSDK-Win64-Shipping.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_eos_ue5_session failed & exit /b 1 )
echo [*] Building test_ini_editor.exe ^(ReFix.ini comment-preserving editor^)...
if not exist build\test_ini_obj mkdir build\test_ini_obj
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /DREFIX_INI_EDITOR_NO_UI /Isrc /Itests /Fobuild\test_ini_obj\ tests\test_ini_editor.cpp src\overlay\overlay_ini_editor.cpp /Febin\test_ini_editor.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_ini_editor.exe & exit /b 1 )
bin\test_ini_editor.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_ini_editor failed & exit /b 1 )
echo [*] Building test_enet_frag.exe ^(ENet unsequenced fragmentation^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Itests /Fobuild\ tests\test_enet_frag.cpp src\photon\pn_enet.cpp /Febin\test_enet_frag.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_enet_frag.exe & exit /b 1 )
bin\test_enet_frag.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_enet_frag failed & exit /b 1 )
echo [*] Building test_module_dedupe.exe ^(Multi-DLL EAT redirection^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /DBUILD_DEDUPE_TEST_DLL /LD /Fobuild\ tests\test_module_dedupe.cpp src\refix_module_dedupe.cpp /Febuild\test_dedupe_dll.dll
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_dedupe_dll.dll & exit /b 1 )
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Fobuild\ tests\test_module_dedupe.cpp /Febin\test_module_dedupe.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_module_dedupe.exe & exit /b 1 )
bin\test_module_dedupe.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_module_dedupe failed & exit /b 1 )
echo [*] Building test_cloud_sync.exe ^(Per-profile Cloud Sync, compare, zero-nag, cross-PC^)...
if not exist build\test_cloud_sync_obj mkdir build\test_cloud_sync_obj
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /DREFIX_STEAM_LINK=0 /Isrc /Isrc\mods /Isrc\mods\crypto /Isrc\mods\miniz /Fobuild\test_cloud_sync_obj\ tests\test_cloud_sync.cpp src\overlay\profile_sync.cpp src\overlay\profile_sync_package.cpp src\overlay\profile_store.cpp src\mods\crypto\monocypher.c src\mods\miniz\miniz.c /Febin\test_cloud_sync.exe advapi32.lib user32.lib shell32.lib ole32.lib
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_cloud_sync.exe & exit /b 1 )
bin\test_cloud_sync.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_cloud_sync failed & exit /b 1 )
echo [*] Building test_radmin_vpn_and_eos.exe ^(Radmin 26/8, EasyTier VPN, CustomBroadcasts, EOSSDK^)...
if not exist build\test_radmin_obj mkdir build\test_radmin_obj
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Isrc\lan_core /Isrc\eossdk /Isrc\include /Isrc\include\steam /Fobuild\test_radmin_obj\ tests\test_radmin_vpn_and_eos.cpp src\lan_core\refix_lan_firewall.cpp src\lan_core\refix_lan_transport.cpp src\eossdk\core\refix_common.cpp src\eossdk\core\refix_config.cpp src\eossdk\core\refix_log.cpp src\eossdk\core\refix_hash.cpp src\eossdk\core\eos_ids.cpp src\eossdk\core\eos_identity.cpp src\eossdk\core\eos_dispatch.cpp src\eossdk\core\lobby_model.cpp src\eossdk\core\eos_online.cpp src\eossdk\net\refix_transport.cpp src\eossdk\net\lobby_directory.cpp src\eossdk\net\steam_backend.cpp /Febin\test_radmin_vpn_and_eos.exe ws2_32.lib iphlpapi.lib advapi32.lib user32.lib version.lib
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_radmin_vpn_and_eos.exe & exit /b 1 )
bin\test_radmin_vpn_and_eos.exe
if %ERRORLEVEL% neq 0 ( echo [!] test_radmin_vpn_and_eos failed & exit /b 1 )
echo [*] Building test_unity_steam_abi.exe ^(Steam readiness and versioned ABI^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Isrc\include /Isrc\include\steam /Fobuild\ tests\test_unity_steam_abi.cpp /Febin\test_unity_steam_abi.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_unity_steam_abi.exe & exit /b 1 )
bin\test_unity_steam_abi.exe build\steam_api64.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_unity_steam_abi failed & exit /b 1 )
bin\test_unity_steam_abi.exe build_lan_pure\steam_api64.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_unity_steam_abi ^(pure ReFix LAN^) failed & exit /b 1 )
echo [*] Building test_ue_lobby_and_rfxs.exe ^(UE lobby, PumpRfxsConnections, Sockets^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Isrc\include /Isrc\include\steam /Fobuild\ tests\test_ue_lobby_and_rfxs.cpp /Febin\test_ue_lobby_and_rfxs.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_ue_lobby_and_rfxs.exe & exit /b 1 )
bin\test_ue_lobby_and_rfxs.exe build\steam_api64.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_ue_lobby_and_rfxs failed & exit /b 1 )
bin\test_ue_lobby_and_rfxs.exe build_lan_pure\steam_api64.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_ue_lobby_and_rfxs ^(pure ReFix LAN^) failed & exit /b 1 )
echo [*] Building test_issue50_live_fixes.exe ^(Godot RFXS ManualDispatch, ShellExecute URI, EOSSDK Presence & Invites^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Isrc\include /Isrc\include\steam /Fobuild\ tests\test_issue50_live_fixes.cpp user32.lib shell32.lib ws2_32.lib /Febin\test_issue50_live_fixes.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_issue50_live_fixes.exe & exit /b 1 )
bin\test_issue50_live_fixes.exe build\steam_api64.dll build\EOSSDK-Win64-Shipping.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_issue50_live_fixes failed & exit /b 1 )
bin\test_issue50_live_fixes.exe build_lan_pure\steam_api64.dll build\EOSSDK-Win64-Shipping.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_issue50_live_fixes ^(pure ReFix LAN^) failed & exit /b 1 )
echo [*] Building test_eos_kws.exe ^(EOS KWS age gate and permissions^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Fobuild\ tests\test_eos_kws.cpp /Febin\test_eos_kws.exe
if %ERRORLEVEL% neq 0 ( echo [!] Error building test_eos_kws.exe & exit /b 1 )
bin\test_eos_kws.exe build\EOSSDK-Win64-Shipping.dll
if %ERRORLEVEL% neq 0 ( echo [!] test_eos_kws failed & exit /b 1 )
echo [*] Verifying pure ReFix LAN binaries have zero ReFix Online helpers or references...
powershell.exe -NoProfile -Command "$ErrorActionPreference='Stop'; if ((Get-ChildItem -Path 'bin\lan_offline' -Recurse -File | Where-Object { $_.Name -like 'refix_steamhost*' -or $_.Name -like 'refix_steamlink*' -or $_.Name -like 'refix_eoshost*' })) { throw 'Found ReFix Online helper files in bin\lan_offline' }; foreach ($dll in 'bin\lan_offline\steam_api64.dll','bin\lan_offline\x86\steam_api.dll') { $txt = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($dll)); if ($txt -match 'refix_steamhost|refix_steamlink|refix_eoshost') { throw \"Found forbidden ReFix Online string in $dll\" } }; Write-Host '[PASS] Pure ReFix LAN binaries clean (no refix_steamhost/refix_steamlink/refix_eoshost)'"
if %ERRORLEVEL% neq 0 ( echo [!] Pure ReFix LAN hygiene check failed & exit /b 1 )
echo [*] Running test_deploy_eac.ps1 ^(Engine detection, EAC shim, deploy/uninstall^)...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\test_deploy_eac.ps1
if %ERRORLEVEL% neq 0 ( echo [!] test_deploy_eac.ps1 failed & exit /b 1 )
echo [*] Building refix_style_lab.exe ^(overlay style designer^)...
cl /nologo /std:c++17 /EHsc /utf-8 /W3 /Isrc /Fobuild\ tools\style_lab.cpp src\overlay\blu_license.cpp src\overlay\overlay_theme.cpp src\overlay\overlay_decor.cpp src\overlay\overlay_appearance.cpp src\overlay\overlay_color_presets.cpp src\overlay\styles\*.cpp src\imgui\imgui.cpp src\imgui\imgui_draw.cpp src\imgui\imgui_widgets.cpp src\imgui\imgui_tables.cpp src\imgui\imgui_impl_win32.cpp src\imgui\imgui_impl_dx11.cpp /Febin\refix_style_lab.exe /link user32.lib gdi32.lib shell32.lib ole32.lib dwmapi.lib imm32.lib d3d11.lib d3dcompiler.lib dxgi.lib
if %ERRORLEVEL% neq 0 ( echo [!] Error building refix_style_lab.exe & exit /b 1 )

if exist "%~dp0sign_dlls.ps1" (
    echo [*] Digitally signing all built binaries...
    powershell.exe -ExecutionPolicy Bypass -File "%~dp0sign_dlls.ps1" -TargetDir "%~dp0build"
    powershell.exe -ExecutionPolicy Bypass -File "%~dp0sign_dlls.ps1" -TargetDir "%~dp0bin"
    echo [OK] All binaries signed successfully!
) else (
    echo [*] Signing skipped: sign_dlls.ps1 is not in the repo. Binaries are built and unsigned.
)
