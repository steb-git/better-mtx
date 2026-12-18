#pragma once

// Streams routed game audio to a Bluetooth DualShock 4's speaker (no-op if none is connected).
void SpeakerStart();
void SpeakerStop();

// Current DS4 lightbar colour (0xRRGGBB). The audio reports carry it so they never blank the lightbar.
void SpeakerSetLightbar(unsigned rgb);
