#pragma once

// Camera access and changes (camera.cpp): the game's view camera, the photo mode's free camera, the Field of View
// setting and extra ride cameras.

// Position in the game's units (inches), orientation as yaw / pitch / roll in radians (yaw 0 = looking along the
// world's +Z, positive = turned right, i.e. towards -X; pitch positive = looking up), horizontal field of view in
// degrees.
struct CamPose {
    float pos[3] = {0, 0, 0};
    float yaw = 0, pitch = 0, roll = 0;
    float hfov = 80;
};

void InstallCamera();
// The camera the world was last drawn with (game thread). False before there is one.
bool CameraRead(CamPose& out);
// While set, every frame the view camera is replaced by this pose (game thread). nullptr = the game's own again.
void CameraSetOverride(const CamPose* pose);
// Player 1's rider position (world), false if unknown.
bool CameraRiderPos(float out[3]);
// Near / far clip distances of the view camera (for depth of field).
bool CameraClip(float& nearZ, float& farZ);
// Projects a world point to the picture (0..1 across / down) with the view camera; false if behind it.
bool CameraProject(const float world[3], float aspect, float& u, float& v);
// The rider's velocity (inches / s) over the last moments before the game paused; false if unknown.
bool CameraRiderVelocity(float v[3]);
// The view camera as rendered: position, right / up / forward, tan(half horizontal field of view).
struct CamView { float pos[3], right[3], up[3], fwd[3], tanX; };
bool CameraView(CamView& out);
// Extra parts of the blur's rider mask (photo mode's Motion Blur and the Speed Blur; user 2026-12-21: the rider beside
// you ghosted, and an oval of ground under the bike never blurred). View space of cv:
//   ground: xyz world up, w the camera's height above the ground under player 1's bike, so dot(xyz, p) + w = a
//   point's height above it; w huge (no cut) while the bike is in the air (flips reach below it there).
//   other[i]: nearby riders (race), xyz their middle, w 1 within ~13 m of player 1 fading to 0 by ~30 m (far riders
//   blur, close ones stay sharp); otherUv[i]: on the picture (uv) and radius (picture heights) for the tap checks.
struct RiderMask { float ground[4]; float other[4][4]; float otherUv[4][4]; };
// The player's and the race's other riders' positions (world, in), player first; returns how many (up to max).
int CameraRiderPositions(float (*out)[3], int max);
void CameraRiderMask(const CamView& cv, float aspect, RiderMask& m);
// Horizontal forward / right directions of a pose (for moving the free camera).
void CameraBasis(const CamPose& p, float fwd[3], float right[3]);
// Player 1's ride camera (0 = head camera, 1.. chase cameras), -1 if unknown; and switching it (game thread,
// outside scripts: it runs the game's HideRiderBody / ShowRiderBody).
int CameraRideIndex();
void CameraSetRideIndex(int idx);
// Milliseconds since the 3D world was last drawn (none on loading screens; cutscenes draw it)
unsigned long CameraMsSinceWorld();
