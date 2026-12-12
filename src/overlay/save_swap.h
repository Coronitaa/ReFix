// Per-profile save folders without hooks.
// The game's known save folder on disk always belongs to one profile (its "owner", recorded in
// %APPDATA%\ReFix\saves.ini). When a different profile starts the game, the owner's files are moved
// into its stash (Profiles\<id>\Saves\<label>) and the new profile's stash is moved back in, before the
// game reads anything. Covered folders:
//   Unreal: %LOCALAPPDATA%\<Project>\Saved\SaveGames      (<Project>\Binaries\Win64\<exe>)
//   Unity:  %USERPROFILE%\AppData\LocalLow\<Company>\<Product>   (from <exe>_Data\app.info)
// Data found there before any profile owned it goes to the profile marked nativeSaves, or to
// %APPDATA%\ReFix\Saves\_pc, so nothing is ever deleted.
#pragma once
#include "profile_store.h"

#include <string>
#include <vector>

namespace refix::overlay::saves {

struct Location {
    std::wstring label;                 // stash folder name, e.g. "UE_Pal" or "Unity_Company_Product"
    std::wstring live;                  // the folder the game uses
    std::vector<std::wstring> keepLive; // entries that stay in place (open logs)
};

std::vector<Location> DetectLocations();

// Checks if pre-existing original PC saves are available for this game.
bool HasOriginalSaves();

// Initializes `profileId`'s stash with a copy of the game's original pre-ReFix saves.
bool InheritOriginalSaves(const std::wstring& profileId);

// Makes `active` the owner of every detected location. Skipped (and logged) while another process of the
// same executable is running, since its files would be moved from under it.
void SwitchTo(const Profile& active, const std::vector<Profile>& all);

// Another process of this game's executable is running on this PC.
bool OtherInstanceRunning();

void EnableMultiInstanceRedirection(const std::vector<Location>& locations, const Profile& active);

// Early initialization & profile gate synchronization
bool IsIsolateSavesEnabled();
bool IsUnityRegistryRedirectActive();
void InitEarly();
void WaitForProfileGate();
void SignalProfileGate();
void SetGateActive(bool active);
void InstallFileSystemHooks();
void UninstallFileSystemHooks();

// Thread-local bypass for internal ReFix operations (sync package collection/extraction)
// so reading/writing real save roots does not trigger game-profile redirection.
struct ScopedBypass {
    ScopedBypass();
    ~ScopedBypass();
    ScopedBypass(const ScopedBypass&) = delete;
    ScopedBypass& operator=(const ScopedBypass&) = delete;
};

std::wstring GetActiveSaveDir(const std::wstring& label = L"");

// A deleted profile no longer owns any folder; whatever is in place is treated as data from before profiles.
void ForgetOwner(const std::wstring& profileId);

// Save folders of every game on this PC that `profileId` owns right now (its saves are live there, not in
// its stash). Paths come from saves.ini [Paths] (recorded by SwitchTo) or are derived from the label.
std::vector<Location> OwnedBy(const std::wstring& profileId);
std::wstring StashOf(const std::wstring& profileId, const std::wstring& label);

// Imports any synced Unity PlayerPrefs registry snapshot into the active profile's isolated HKCU subtree.
void SyncUnityRegistryAfterPull(const std::wstring& profileId);

// Profile-isolated Unity PlayerPrefs operations (HKCU\Software\ReFix\Profiles\<id>\Unity\<Company>\<Product>).
bool UnityPrefHasKey(const char* key);
int32_t UnityPrefGetInt(const char* key, int32_t defaultVal);
float UnityPrefGetFloat(const char* key, float defaultVal);
std::string UnityPrefGetString(const char* key, const char* defaultVal);
bool UnityPrefSetInt(const char* key, int32_t val);
bool UnityPrefSetFloat(const char* key, float val);
bool UnityPrefSetString(const char* key, const char* val);
void UnityPrefDeleteKey(const char* key);
void UnityPrefDeleteAll();
void UnityPrefSave();

} // namespace refix::overlay::saves
