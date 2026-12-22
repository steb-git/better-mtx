#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Photo mode: writes a picture as PNG into Pictures\MTX Mototrax Captures on a worker thread (Windows Imaging
// Component). pixels = 24-bit BGR rows, top to bottom, width * 3 bytes each.
void PhotoSaveAsync(std::vector<uint8_t> pixels, int width, int height);

// The last finished save: seq goes up by one per photo; ok false = it couldn't be written. path is the file.
struct PhotoSaveResult { unsigned seq = 0; bool ok = false; std::string path; };
PhotoSaveResult PhotoLastSave();
// Photos queued or being written (the photo mode waits for none; this is for the log at exit).
int PhotoSavesPending();
// Background test: save into this folder instead (before the first photo).
void PhotoSaveSetFolder(const std::wstring& dir);
