#pragma once

namespace pa::offline {

void Initialize();
void Tick();
void MainThreadTick();
void LogLoadingGate(void* menuSceneLoader);
bool IsEngaged();
bool IsFinished();

} // namespace pa::offline
