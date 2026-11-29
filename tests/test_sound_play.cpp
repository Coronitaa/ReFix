// Playback smoke test: the real sound::Play/Preview/PlayDemo on the real audio device (3 short cues, quiet).
// Only checks that nothing hangs or crashes; the pack-store functions are stubbed (no files, no profile dir).
#include "overlay/overlay_sound.h"
#include "overlay/overlay_sound_packs.h"

#include <windows.h>
#include <cassert>
#include <cstdio>

namespace refix::overlay::sound {
bool PackExists(const std::string&) { return false; }
bool LoadCustomCue(const std::string&, CueGroup, std::vector<int16_t>&) { return false; }
}

using namespace refix::overlay::sound;

int main() {
    SetVolume(15);
    SetEnabled(true);
    SetPack("coins");
    Play(Cue::Select);
    Sleep(300);
    SetPack("boom");
    Play(Cue::Notify);
    Sleep(500);
    PlayDemo("lofi");
    assert(DemoRunning("lofi"));
    for (int i = 0; i < 40; ++i) { Sleep(50); TickDemo(); }
    StopDemo();
    assert(!DemoRunning());
    // Muting the game must leave the overlay's own session alone (this process has no other session).
    assert(!SetProcessAudioMute(true));
    SetProcessAudioMute(false);
    std::puts("test_sound_play: ok");
    return 0;
}
