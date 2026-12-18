#pragma once
// The project's name, shown to the player and used for its files (BetterMTX.asi / .ini / .log).
// Until 1.2.0 it was "MTX Enhanced" (MTXEnhanced.*): those files are taken over on first start / install.
// Internal identifiers keep the old prefix on purpose: the MTXE_ script functions and mtxe_ menu scripts (in
// players' patched qb.pre), the .mtxe-backup files and the virtual pad GUIDs ("MTXE", bound in the registry).
#define BMTX_NAME "Better MTX"
#define BMTX_FILE "BetterMTX"
#define BMTX_OLD_FILE "MTXEnhanced"
