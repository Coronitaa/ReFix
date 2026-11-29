// Sound packs on disk: the built-in list, the player's custom packs (%APPDATA%\ReFix\Sounds\<id>\pack.ini and one
// normalised WAV per cue group) and the "choose a file" import, which runs on its own thread.
#pragma once
#include "overlay_sound.h"
#include "overlay_sound_wav.h"

#include <string>
#include <vector>

namespace refix::overlay::sound {

struct PackInfo {
    std::string id;
    std::string nameEn, nameEs;   // custom packs: the player's name in both (UTF-8)
    bool custom = false;
    std::string descEn, descEs;   // built-in packs: one line shown as a tooltip
};

// Built-in packs first, then custom ones (oldest first). Cached; refreshed by the functions below.
const std::vector<PackInfo>& Packs();
constexpr int kMaxCustomPacks = 12;

bool PackExists(const std::string& id);
std::string CreatePack(const std::string& nameUtf8);   // new id, or "" (limit reached / disk error)
bool RenamePack(const std::string& id, const std::string& nameUtf8);
bool DeletePack(const std::string& id);

// File name the player picked for a group ("" = nothing chosen, the Soft sound plays).
std::string CueFileName(const std::string& id, CueGroup group);
bool ClearCue(const std::string& id, CueGroup group);
// The group's converted WAV as mono PCM at kRate; false when the group is empty or unreadable.
bool LoadCustomCue(const std::string& id, CueGroup group, std::vector<int16_t>& pcm);

enum class ImportError { None, Cancelled, Unsupported, Unreadable, Silent, Disk };
struct ImportResult {
    ImportError error = ImportError::None;
    std::string packId;
    CueGroup group = CueGroup::Open;
};
// Opens the Windows file dialog on a worker thread, then decodes and stores the file. Returns false while an
// import is already running. The UI polls PollImport once per frame.
bool BeginImport(const std::string& packId, CueGroup group);
bool ImportBusy();
bool PollImport(ImportResult& out);   // true once when a job finished (the slot is then free)

} // namespace refix::overlay::sound
