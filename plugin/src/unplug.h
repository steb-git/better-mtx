#pragma once
// Controller disconnected popup (see unplug.cpp).
void UnplugPoll();                                            // game thread, every frame
bool __cdecl MTXE_ControllerPopupClosed(void* params, void* script);   // script CFunction
