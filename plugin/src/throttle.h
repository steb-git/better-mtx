#pragma once

// Part throttle / part braking from how far the gas and brake triggers are pulled ([Controls] AnalogTriggers).
// The game's gas and brake are on/off; the bike physics turns them into wheel torques. This scales those torques for
// the local players' bikes (throttle.cpp), so the buttons stay held as before (no flicker, no replayed press events).
void InstallThrottleHook();
// Called from the pad update for each local player: torque factors 0..1 (1 = full, the game's own torque).
void ThrottleSet(int player, float gas, float brake);
// Trigger pull (0..1) -> torque factor: light at the press point, full near the end of the travel.
float ThrottleCurve(float pull, float pressPoint);
