// Short, quiet interface sounds for the overlay. Cues come from the active sound pack: a built-in one
// (synthesised in memory) or a custom one (files copied under %APPDATA%\ReFix\Sounds). Only the active pack
// is held in memory, built on first use. Off with [Overlay] Sounds = false.
#pragma once
#include <string>

namespace refix::overlay::sound {

enum class Cue {
    Open,      // overlay opens
    Close,     // overlay closes
    Select,    // a button or tile is activated
    Move,      // keyboard/controller focus moves to another item
    Notify,    // invite or notification
    Denied,    // the action is not possible
    // Achievements: a soft tick for progress, then chimes that grow with the rarity (fewer players, more notes).
    AchievementProgress,
    AchievementCommon,       // more than 50 % of players
    AchievementUncommon,     // 20-50 %
    AchievementRare,         // 10-20 %
    AchievementVeryRare,     // 5-10 %
    AchievementUltraRare,    // 5 % or less
};
constexpr int kCueCount = 12;

// What a custom pack lets the player pick: one file per group.
enum class CueGroup { Open, Close, Click, Move, Notify, Achievement };
constexpr int kCueGroupCount = 6;
CueGroup GroupOf(Cue cue);            // Denied shares Notify's file; every achievement chime shares Achievement's
Cue PreviewCue(CueGroup group);       // the cue a group's preview button plays

void SetEnabled(bool enabled);        // the "Interface sounds" setting (achievement chimes have their own)
void ForceOff();                      // [Overlay] Sounds = false in ReFix.ini: nothing sounds, whatever the settings say
void SetPack(const std::string& packId);   // unknown or missing pack = "soft"
const std::string& ActivePack();
void SetVolume(int percent);          // 0..100; the buffers are rebuilt on the next cue
void Reload();                        // forget the built buffers (a custom pack's file changed)
void Play(Cue cue);
void Preview(Cue cue);                // like Play, but also while "Interface sounds" is off (settings screen)
// Demo of a pack without selecting it: Open, Select, Move, Notify, a rare achievement, one after the other. Driven by
// TickDemo() once per UI frame (no thread); a new demo or StopDemo() cancels the one running.
void PlayDemo(const std::string& packId);
void StopDemo();
bool DemoRunning(const std::string& packId = "");   // "" = any pack
void TickDemo();
// Mutes / unmutes the game's audio session (never the overlay's own). True when a session of the game was found.
bool SetProcessAudioMute(bool mute);

} // namespace refix::overlay::sound
