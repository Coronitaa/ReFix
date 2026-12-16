#pragma once

namespace pa::p2p {

bool IsHybridP2PEnabled();
void InstallHooks();
bool HandleMapsLoopStartGame(void* mapsLoopController);
bool HandleMapsLoopChangeScene(void* mapsLoopController);

} // namespace pa::p2p
