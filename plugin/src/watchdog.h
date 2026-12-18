#pragma once
// Hang watchdog (see watchdog.cpp): a dump of all threads when the game stops drawing frames.
void WatchdogStart();
void WatchdogBeat();   // game thread, once per frame
