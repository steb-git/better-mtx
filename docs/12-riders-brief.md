# Raising the MTX Mototrax race rider limit to 12: technical brief

Target: `MTX.exe` (base 0x400000, 32-bit, LAA copy available). Every address below is a VA in the original exe (`backup\MTX.exe.orig`).

Evidence labels:
- **V** (verified): the disassembly or script line was checked by a second pass.
- **I** (inferred): it follows from the code shape, or the verifier did not re-check it.
- **Missed**: a verifier found it after the first research pass.

---

## 1. Summary

**Current limit: 8 riders, the player plus 7 AI.** No single constant sets it. The cap is enforced in three layers that do not check each other:

1. **Gates in scripts and config.** Each of these alone stops a 9th rider:
   - `GetInitialNumRiders` clamps the level's `num_riders` to 1..8. Values out of range become **1**, a solo race.
   - The game mode's `max_players` is 8 for exhibition and career races, and 6 for track-editor races.
   - `AddDroneSkater` has a `max` parameter that defaults to 8.
2. **Engine structures with exactly 8 per-rider slots, none bounds-checked.** These are the real blockers:
   - the skater-pointer cache in `Mdl::Skate`
   - the per-rider heap arrays in `Mem::Manager`
   - the profile slots in `PlayerProfileManager`
   - the `RaceManager` rank arrays
   - the stack array in `GetRaceSeriesRiderInfo`
   - the `startgate_pos` table in level data
   - the AI engine-sound table
   - about 30 loops hard-coded to `< 8`
3. **Soft and cosmetic limits:**
   - 8-row HUD, 8 track-map dots, a one-character rank digit
   - 8 engine-sound slots, so bikes 9-12 are silent
   - collision loops to 8, so bikes 9-12 do not collide
   - pair counters sized 10 (I)
   - particle pool of 25 containers

**Short answer: feasible, but not as a simple constant change.** If you raise `max_players` or `num_riders` before the engine work is done, you get either no change (because of the clamp) or memory corruption:
- Rider 9 (index 8) reads `Skate+0x4D8`, the local player's skater, so it aliases the human.
- Its profile slot overwrites the manager's own index field.
- Its heap index reads the wrong heap array.

Raw resources are not a problem. Each rider costs 0xC8320 bytes (about 0.8 MB) of CRT malloc, so 12 riders are about 9.4-9.8 MB, which is trivial under LAA. D3D9 draw cost is trivial too, and there are 48 DirectSound voices.

**Biggest blockers, in order of work:**
1. Moving the `Mdl::Skate` skater cache. About 120 inlined sites, and every site must be confirmed to belong to `Mdl::Skate`.
2. Moving the 4 per-rider heap arrays in `Mem::Manager`, and probably also the 32-entry heap registry.
3. `RaceManager` arrays. The new layout does not fit disp8, so its methods have to be rewritten or hooked.
4. `PlayerProfileManager` slots.
5. `GetRaceSeriesRiderInfo`, which overflows its stack frame. Series and career races only.
6. A 12-entry `startgate_pos` per level, plus start-gate geometry wide enough for 12 bikes.

Recommended approach: a table-driven patch set in the existing ASI plugin. It verifies the original bytes at every site before writing, allocates new arrays, repoints displacements, rewrites a handful of routines in caves or hooks, and raises loop bounds. Get 9 riders stable first, then go to 12.

---

## 2. What limits the count today

| # | Area | Where | Current | Status |
|---|---|---|---|---|
| 1 | Level rider count clamp | `GetInitialNumRiders` 0x4E3860; `cmp eax,8` at 0x4E3893 (imm at **0x4E3895**). Out of range → `mov eax,1` at 0x4E3898 | 1..8, otherwise 1 | V |
| 2 | Level `num_riders` | MotoXLevels.qb: 16 race levels = 8; Paddock 4 (@0x4E9F); TrackEditor 1 (@0x51EC); TrackEditorPlayLevel 6 (@0x552B) | 8 / 6 / 4 / 1 | V |
| 3 | Game mode `max_players` | MotoxGameModes.qb: exhibition_race @0x1482 = 8, career_race @0x2046 = 8, track_editor @0xEA0 = 6, track_editor_race_series @0x128C = 6. Read by `GetMaxPlayers` 0x47A570 (crc 0x4D42E61D) | 8 | V |
| 4 | `AddDroneSkater` | CFunc 0x4E89E0. `max` default 8 at 0x4E8A30. Gate `cmp count,max_players` at 0x4E8AC1. Gate `cmp count,max` at 0x4E8AF8. New id = `GetNumSkaters` (0x4E8B04 → 0x4375B0) | 8 | V |
| 5 | **Skater-pointer cache** | `Mdl::Skate` [0x6D2C28], object 0x4E8 bytes (alloc `push 0x4E8` at 0x48C85A). Cache at +0x4B8..+0x4D4 (8 dwords), count at +0x4B4 (9 = invalid). +0x4D8 is the **local human skater ptr**; +0x4DC/+0x4E0 are other fields; +0x4E4 is the frame-time float. Rebuild 0x489610 (bound `cmp edi,8` at 0x4896D6). Clears at 0x487DD2, 0x488B35, 0x489617, 0x48C8C9. About 120 inlined `cache[i]` reads with no index check | 8 slots | V |
| 6 | Skate ctor per-index loop | 0x48C2E9-0x48C35E, `cmp ebp,8` at 0x48C35B. Inits records at +0x420 (stride 8: dword index + flag bytes +0x424..0x426), a dword array at +0x460 (written as `[ebx-0x58]` with ebx = cache base) and component flags +0x2D0/+0x2D1 | 8 | V (missed) |
| 7 | Per-rider heaps | `Mem::Manager` static at 0x732830 (0x400 bytes, placement new at 0x55CDFF; ptr at [0x732C50]). skater region[8] +0x128, heap[8] +0x148, geom region[8] +0x168, geom heap[8] +0x188. Bounds: 0x55CA40, 0x55CB1F, 0x55CE74, `push 8` at 0x55CEDB. Index from 0x489260 (free slot mod `max_players`). Used in add_skater 0x48CA19 | 8 | V |
| 8 | Heap registry | `Mem::Manager` +0x00..+0x7C (32 ptrs), count +0x80, context ptr +0x84, stack +0x88. Add 0x55B7E0 (store 0x55B82D) plus inline adds 0x55C3AE, 0x55C44B (also 0x55C87B per the engine lens). No overflow check | 32 | V (mechanism); I (runtime count) |
| 9 | Profile slots | `PlayerProfileManager` at Skate+0xDC, alloc `push 0x58` at 0x48BFB9, ctor 0x4A1390. Slots at +0x14..+0x30, current index at +0x34. `AddDroneSkater` writes slot[id] (0x4A1133); slot 8 = the index field itself | 8 | V |
| 10 | RaceManager ranks | Skate+0x4B0, alloc `push 0x8C` at 0x48C360, ctor 0x4EB210. 3 arrays of 8 at +0x2C/+0x4C/+0x6C. Builder 0x4ED900 (0x4EDA8D, 0x4EDAA4, `mov ecx,8` at 0x4EDAA9). Zero-fill at 0x4EDAC0 uses a fixed `+0x20` array distance. Remover 0x4EB400 | 8 | V |
| 11 | Grid shuffle / start slots | 0x4EB580: six bounds at 0x4EB605/634/6AC/6FF/7C5/7F4. Slot at `[skater+0x39C]+0xAC` | 8 | V (bounds); I (purpose) |
| 12 | `startgate_pos` | MotoXLevels.qb `sg_pos_default` @0xAAF1: 8 entries, X = ±66..±264. All 19 level structs use it. Read at 0x4AD9B5, 0x4B0447, 0x4B0FE7 via `CArray::GetStructure` 0x4077F0, **no bounds check**. Slot = Rnd(`max_players`), re-rolled until unique (0x4B108A-0x4B1136) | 8 | V |
| 13 | Slot-uniqueness loop | 0x4B10BF `mov ebp,0x4B8` … `[ecx+ebp]`. Counts to the real skater count but reads the 8-slot cache | 8 | V |
| 14 | `GetRaceSeriesRiderInfo` | CFunc 0x4E99A0, `sub esp,0x40`. Array at [esp+0x28] filled for i < `num_riders` with no clamp (0x4E99E6-0x4E99FB). Entries 8/9/10 overwrite the return address, arg1 and `num_riders` | 8 | V |
| 15 | `GetUniqueSkaterName` | 0x4E9730: clamp at 0x4E97E7/0x4E97EC. 8-dword used-name array at [esp+0x2C], directly followed by the 64-entry candidate array at [esp+0x4C] | 8 | V |
| 16 | Series roster | MotoxCareerUtils.qb `num_riders_in_series = 8` (@0x2313, @0x2355), selection `num_riders = 8` (@0x2402). MotoxCareer.qb `current_series_riders` default 8 (@0x3DD). The fill loop in `GetRandomNpc/ProRidersForSeries` (0x4E77A0 / 0x4E7B90) has no exit if the pool runs short | 8 | V (values); I (hang) |
| 17 | Other loops hard-coded to 8 | 0x47230D, 0x4B0998, 0x4B0E98, 0x4F9794/0x4F9847 (EnableActuators; param default 8 at 0x4F975C), 0x4FA149, 0x4FA1C4, 0x4FA41D, 0x4FF571, 0x5006E2, 0x50802F, 0x50827E; `cmp esi,0x4D8` at 0x4F8529/0x4FA9AC/0x50437E; 0x48A581 (`cmp esi,7`), 0x48A5CC, 0x48A66D (fn 0x48A4D0) (missed); 0x4C5250 (wrap at 7) | 8 | V |
| 18 | Index clamps / mod 8 | `ResetRider` 0x4E3D16 (accepts 0..8, off by one: index 8 reads +0x4D8). Next-skater-id cycle 0x486DD7 `and esi,0x80000007`. 0x486D70 loop over `this+0x40C[8]` (owner unknown) | 8 | V |
| 19 | HUD position list | Script `motox_create_hud_race_posn_info` `$num_riders = 8` (@0x57B2). `UpdateHUDRacePositions` 0x5932B0, bound at 0x593754 (imm 0x593756). Rank char `add bl,0x31` at 0x593505 | 8 rows, 1 digit | V |
| 20 | HUD track map | Script `motox_create_hud_track_map` `$num_riders = 8` (@0x5EBB). `UpdateHUDTrackMap` 0x5937E0, bound at 0x593A62 (imm 0x593A64). `motox_indicator_color_array`: 8 colours + 1 blank, also indexed by object id (@0x4447) | 8 | V |
| 21 | AI engine sound table | 0x6D3F20, 8 × 12 bytes, end at 0x6D3F80. Round-robin index at 0x6D3F84, emitter registry at 0x6D3FA0, so the table **cannot grow in place**. Register 0x4CBDB0, gate 0x4CB0C0, rotation 0x4C9EA0 (`and eax,0x80000007` at 0x4C9EE4/0x4C9F18) | 8; bike 9+ silent | V |
| 22 | Engine pitch table | float[8] at 0x65A880, read at 0x4CBDF4/0x4CBE4B. Indexes 8-11 read 150/105/150/105 | 8 | V (data) |
| 23 | Bike-vs-bike collision | 0x4B05B0 (bounds 0x4B0604, 0x4B0862) and 0x4B08C0 (0x4B0998, 0x4B0E98). They walk cache+0x4B8 **directly, with no GetSkater fallback** | 8 | V |
| 24 | Pair contact counters | CSkater+0x358, 10 dwords cleared at 0x4AD313-0x4AD349. Indexed by the other skater's [+0x28C] at 0x4ADDFE, 0x4AFE92, 0x4B083B/4A/53 | 10 | V (clear); I (size) |
| 25 | Competition standings | Skate+0x3F0 obj, 8 × 0x40 at +0x30. Bounds 0x477E00, 0x478582, 0x4789A5, plus debug loops 0x477C97/0x477D5D | 8 | V (not used by races) |
| 26 | Bike emitters | Registry 0x6D3FA0 has 16 slots (0x4D919E). DustParticles.qb `numcontainers = 25`, `numparticles = 128`. Emitters heap 0x64000 (0x55C286) | 16 / 25 | V (bounds); I (per-bike usage) |
| 27 | Net cap | `-MAXPLAYERS` clamp 0x4611FE (imm8 at 0x461200 and imm32 at 0x461204). Net modes `max_players` 2-6. Net player tables not traced | 8 | V (clamp only) |
| 28 | Park/track-editor restart table | Park mgr +0xC4: 18 entries × 0x24. Type ranges from the switch at 0x51D130 give 2 + 6 = 8 player starts. Error string 0x62B014 | 8 | V (missed) |

Not limits (do not patch):
- `ai_race_pacing[8]` and the 0x4D4040 clamp. Both are indexed by difficulty or laps (`laps_in_race`), not by rider.
- Replay table, 20 entries (0x4EF01B).
- DirectSound pool, 48 voices.
- `cmp [Skate+0x4B4],8 / jbe` count idiom (about 54 copies). Above 8 it falls back to walking the list, which is correct, only slower.

---

## 3. Implementation plan (in order)

### Step 0: Instrumentation first (ASI, no behaviour change)
- Log these per frame or per event:
  - `[[0x732C50]+0x80]` (registered heap count) in the menu, the paddock, a stock 8-rider race, and a cutscene
  - `GetNumSkaters`
  - `Skate+0x4B4`
- Hook the debug printf 0x401A40 and watch for:
  - `too many registered CBikeEmitter` (0x61E628)
  - `not enough memory allocated for bike emitters` (0x633A44)
  - `No free slots exist for this type of restart point` (0x62B014)
  - `WARNING - no Player1 restart point` (0x61BD74)
- Use `DumpHeaps`/`AnalyzeHeap` (0x4FD580 / 0x4F2FC0) for real per-rider heap usage.

### Step 1: Engine structures (ASI patch table, every write verified against the original bytes)

**1a. `Mdl::Skate` skater cache (the largest job).**
- Change the allocation at 0x48C85B from imm32 0x4E8 to 0x518. Put the new cache at +0x4E8 (12 dwords, up to +0x517).
- Leave +0x4D8/+0x4DC/+0x4E0/+0x4E4 where they are. Moving them instead is a similar number of sites (about 105) and gains nothing.
- Repoint every `Mdl::Skate` site. The candidate list is `docs/12-riders/cache_sites.txt` (121 sites; `docs/12-riders/eights.txt` lists every compare/push of 8 found by the sweep). The forms to rewrite:
  - disp32 `[r+i*4+0x4B8]` → 0x4E8, patched in place at the same length;
  - element displacements 0x4BC..0x4D4 → 0x4EC..0x504;
  - immediates `mov reg,0x4B8` / `mov [esp+x],0x4B8` / `add reg,0x4B8` / `lea r,[r+0x4B8]`;
  - loop ends `cmp esi,0x4D8` → 0x518 (0x4F8529, 0x4FA9AC, 0x50437E);
  - `lea eax,[ebp+0x4BC]` loops (0x4EB5C0, 0x4EB66A, 0x4EB785).
- **Trap: base-relative fields.** The ctor loop 0x48C2E9 does `lea ebx,[esi+0x4B8]` and writes `[ebx-0x58]`, which is the +0x460 array. Any site that takes the cache address and uses other ebx-relative displacements must have those re-based too. Audit each lea/mov site for this.
- **Trap: other classes.** Not every +0x4B8 hit is `Mdl::Skate`. Byte accesses at 0x4AA0B7 and 0x4B9290 belong to other classes. These copy sites must be classified before bulk patching: 0x4AACA2, 0x4B1767-0x4B17D4, 0x4BD15E, 0x528ACB-0x528B48, 0x52BF63-0x52BF99, 0x53D29D-0x53D303.
- Rewrite the four clear routines in a cave so each zeroes 12 slots plus +0x4D8: 0x487DD2, 0x488B35, 0x489617, 0x48C8C9 (the last is in add_skater, which then sets +0x4B4 = 9).
  - The "invalid" marker 9 must become a value above 12, e.g. 13. Then the `cmp [+0x4B4],8` idiom still means "valid only if ≤ 8, otherwise walk the list", which stays correct.
  - Raising those 54 thresholds to 12 is optional and only a speed gain.
- Change the rebuild bound at 0x4896D6 from 8 to 12.
- Change the ctor loop bound at 0x48C35B from 8 to 12. Only do this after deciding where the +0x420 records and the +0x460 array go (step 1f).

Why moving the cache is required (I checked whether reading through the slow path could avoid it): the inlined pattern is `p = cache[i]; if (!p) p = GetSkater(i)`. `cache[8]` is the non-null local-player pointer, so a fallback never triggers. The collision loops have no fallback at all. Hooking only the race CFunctions to call `GetSkater(i)` (0x4894A0) is a stop-gap for those functions. It does not fix the roughly 100 other sites.

**1b. `Mem::Manager` per-rider heap arrays.**
- Allocate 4 × 12 dwords of static memory in the ASI and zero them.
- The manager always lives at 0x732830. So every `[reg+idx*4+0x128/0x148/0x168/0x188]` can have its disp32 set in place to `new_addr - 0x732830 + k`, but **only where reg is proven to be the manager**.
- Sites to patch:
  - create/delete code 0x55C8F0, 0x55BB10, 0x55BB70;
  - the init in 0x55C0E2 and the zeroing at 0x55C47E-0x55C520;
  - 0x48CA19;
  - 0x44B621, 0x471F53 (+0x148 heap 0), 0x4A4FE5, 0x4B2BF3, 0x4C6AE1, 0x4C8ED1, 0x4C90D7, 0x4C97F8, 0x4DC970, 0x4DCF37, 0x4DDA6C, 0x4FDB10 (+0x188 heap 0), 0x506951, 0x506B2B, 0x506B89, 0x509BA8, 0x53ADEF, 0x57A34F, 0x57A4C4, 0x57A729, 0x592265, 0x5922D2.
- Also audit all of 0x55B000-0x55D000 for +0x128..+0x1A7.
- Change bounds from 8 to 12 at 0x55CA40, 0x55CB1F, 0x55CE74 and 0x55CEDB (`push 8`).
- Heap-name lookup 0x55BD00 only has names SkaterGeom0..3. Higher indexes get the generic names `skaterX`/`skaterGeomX`, which is harmless.
- If modded rider or bike models are larger, raise the region sizes 0x1ADB0 (0x55C356, 0x55C97F) and 0xAD570 (0x55C3F3, 0x55C9EA).

**1c. Heap registry (32 entries).**
- Static estimate: 10 at baseline + 2 per extra rider = 32 at 12 riders, which is every slot. The 33rd add (cutscene heaps 0x55B986/0x55B9A1, debug 0x55BA20, NetMisc 0x55C5D1, Park Editor 0x51FBEF) writes the count at +0x80 and then corrupts the context ptr at +0x84. The engine lens estimated more heaps, so the step 0 runtime count decides this.
- Fix: move the list to a 64-entry ASI array and patch every `[mgr+idx*4]` and `[mgr+0x80]` use:
  - add 0x55B7E0 and the inline adds at 0x55C3AE, 0x55C44B, 0x55C87B;
  - remove 0x55B850 (0x55B857/0x55B869/0x55B877) and the swaps at 0x55CA72/0x55CAE0;
  - the AnalyzeHeaps/DumpHeaps iteration.
- Hooking 0x55B7E0 alone is **not enough**.
- Possible fallback (I): 11 riders leaves 2 spare slots, enough for one cutscene pair.

**1d. `PlayerProfileManager`.**
- Change the allocation at 0x48BFBA from 0x58 to 0x88. Move the array to +0x58 (12 dwords, up to +0x87). This still fits disp8, so the indexed sites patch in place (0x14 → 0x58): 0x4A0E13, 0x4A0E24, 0x4A1133, 0x4A115D, 0x4A1194, 0x50E4A5, 0x50F164, 0x50F245, 0x50F298, 0x50F375, 0x512BCC, 0x5EEAF6.
- Also find the **non-indexed** reads of +0x14..+0x30 (profile 0 is probably read directly) and move them.
- Fix the ctor 0x4A1390 so it clears 12 slots. Fix the dtor loop 0x4A142E (`mov ebx,7` → 11, start +0x18 → +0x5C).
- Check every other user of Skate+0xDC that indexes by skater.

**1e. `RaceManager`.**
- Grow the allocation at 0x48C360 from 0x8C to at least 0xBC (+0x2C plus 3 × 0x30). The new array offsets (+0x5C, +0x8C) go past disp8, so the instructions change length and cannot be patched in place.
- Rewrite or hook the class methods in the ASI. Sites involved: 0x4EB400 (remover; 0x4EB417/0x4EB448/0x4EB498/0x4EB4E8), 0x4ED900 (builder; 0x4EDA21/0x4EDA33/0x4EDA76, bounds 0x4EDA8D/0x4EDAA4/0x4EDAA9), the zero-fill at 0x4EDAC0 (`+0x20` → `+0x30`), lookup 0x4EC760, 0x4EBEF1, 0x4EC660, 0x4ED5DA, 0x4ED6B8, 0x4ED7D0/0x4ED7E3, 0x4ED834, 0x4EDB1B.
- Simpler alternative: keep the object, store a pointer to a 3 × 12 side buffer, and rewrite the same methods to use it. A scan of 0x4EAA00-0x4EEB93 found no other 8-bounds.

**1f. Skate +0x420 records and +0x460 array.**
- +0x420..+0x45F is 8 records of 8 bytes (dword index + flags). +0x460..+0x47F is 8 dwords (the controller map, written by `BindControllerToSkater` 0x507F13, read at 0x439C09/0x508098/0x5080B6).
- Decide whether the records are keyed by skater id or by controller: setter 0x487C90, readers 0x5054F4/0x505584/0x505614/0x532EE2, loops 0x4F9794-0x4F9847, 0x4FF571, 0x500640-0x5006E2.
- If keyed by skater id, move them into the enlarged Skate tail and raise the loops to 12. Cheap option: drones never need actuators, so clamp index < 8 in 0x487C90 and its readers.

**1g. Loop bounds, clamps and modulos.** These are imm8 8 → 12 (or 7 → 11) in place:
- every loop in table row 17;
- 0x4896D6 and 0x48C35B;
- the six shuffle bounds in 0x4EB580;
- `ResetRider` 0x4E3D16: clamp to 11, fixing the off-by-one;
- `GetUniqueSkaterName`: the clamp alone is not enough, because the 8-dword used-name array sits directly before the candidate array. Rewrite the function in the ASI, or enlarge the frame (`sub esp,0x13C`) and shift the candidate array.

Replace `and esi,0x80000007` at 0x486DD7 with a real modulo 12 in a cave. Identify the owner of `this+0x40C[8]` (0x486D70) and move it if it is keyed by skater id.

**1h. `GetRaceSeriesRiderInfo` (0x4E99A0).** Replace the CFunction in the ASI with a version that uses a 12+ or dynamic array. The frame cannot be fixed in place. It also reads the cache (0x4E9AD4), and it assumes `rider_array` index == skater index, which `CompleteRosterScript` preserves.

**1i. Series rider pickers.** Audit the frames of `GetRandomNpcRidersForSeries` 0x4E77A0 (frame 0x12C) and `GetRandomProRidersForSeries` 0x4E7B90 (frame 0x128) for fixed per-rider stack arrays (not verified). Add an exit to the fill loop at 0x4E7AA8 when the candidate pool is short; otherwise it can hang (I).

### Step 2: Caps (only after step 1 is in)
- 0x4E3895: `08` → `0C` (`GetInitialNumRiders`).
- 0x4E8A34: `AddDroneSkater` default `max` 8 → 12. Optional if the scripts pass `max`.
- Leave 0x461200/0x461204 (`-MAXPLAYERS`) alone unless you want 12 online players, which is out of scope: the net tables are untraced.

### Step 3: Scripts (qb.pre; recompile or patch the .qb)
- **MotoxGameModes.qb**: `max_players = 12` in `mode_motox_exhibition_race` (@0x1482), `mode_motox_career_race` (@0x2046), and for editor-built tracks `mode_motox_track_editor` (@0xEA0) and `_race_series` (@0x128C).
  - Do **not** use `mode_motox_exhibition_modded_race` (@0x1678, max 5). It is a scored free-ride mode (`is_motox_free_ride=1`, `is_motox_race=0`) and has nothing to do with modded tracks. For modded tracks, use `MotoxExhibitionRace` or add a new race mode with `max_players = 12`.
  - `max_players` also sets the Rnd() range for start slots, so every level played in that mode needs at least 12 `startgate_pos` entries.
- **MotoXLevels.qb**:
  - set `num_riders = 12` in each level struct that should run 12 (and in `Level_TrackEditorPlayLevel` @0x552B for editor tracks);
  - add `sg_pos_12riders` (step 4) and point `startgate_pos` at it;
  - debug: `SwitchCameraTarget` `GetRandomValue b = 8` (@0x995F).
- **MotoxCareerUtils.qb / MotoxCareer.qb** (series and career only): `num_riders_in_series` @0x2313/@0x2355 and `num_riders` @0x2402 → 12; default `current_series_riders` with 12 entries (@0x3D5).
  - `current_series_riders` is stored in the career save: check save compatibility.
  - Make sure at least 12 non-player riders are eligible on a fresh save.
  - Optional: extend `motox_series_race_position_points` [10 7 4 2 1] for balance. Its lookup is bounds-checked.
- **MotoxNewHUD.qb**: `$num_riders = 12` at @0x57B2 and @0x5EBB. Add at least 4 colours to `motox_indicator_color_array` and keep the trailing blank.
  - It is also indexed by object id (@0x4447), so it needs entries up to the maximum id.
  - 12 rows × 20 px from y=114 end near y=354 of 480. Check for overlap with other HUD elements.
- **MotoxMenusMain.qb** (debug): `motox_option_restart_rider_count` (@0x8A76) and `option_max_value` (@0x8D53) → 12. **MotoxMenusCareer.qb**: debug place `option_max_value` (@0x6DA6) → 12. The standings screen is driven by `num_riders`, so check it fits on screen.
- **DustParticles.qb**: `numcontainers` 25 → about 40. That needs about 287 KB, which fits the 0x64000 emitters heap; enlarge it at 0x55C286 if needed.
- Race-start scripts (MOTOX_RaceManager.qb `CreateRidersArray` / `ForEachIn $RidersArray`) need no change. Goal races (`CMP_Goal_*Race`) hard-code `drone_rider` 1-3 and are not affected.

### Step 4: Level data (what each 12-rider track must provide)
1. **A level struct**: `level_game_type = is_motox_race`, `num_riders = 12`, `startgate_pos = <12-entry array>`, the 8-entry `ai_race_pacing` copied unchanged, and `hud_track_map_*` etc.
2. **A 12-entry start table.** Each rider's position is the restart node's position plus `startgate_pos[slot].Position`, rotated by the node's matrix (0x4AD950, 0x4B0FC0). There is no bounds check, so **fewer entries than `max_players` means an out-of-bounds read**. Layout options:
   - A. Keep 66-unit spacing: ±33, ±99, ±165, ±231, ±297, ±363.
   - B. Fit 12 into the current ±264 width at about 48 spacing. Works on stock gate geometry, but risks bike contact.
   - C. A second staggered row using Z < 0.
   - Put slots 0-7 at their current positions if you want 8-rider races to look unchanged.
   - Every race level in a 12-player mode needs this, including stock tracks. Alternative: patch 0x4AD9DF / 0x4B046C / 0x4B11A5 to clamp or wrap the index.
3. **Exactly one Restart node**: `Type=Player1`, `restart_types=[Player1]`, at the gate centre, with local X along the gate and forward down the track. Per-rider start nodes are **not** read.
4. **Scene sectors named exactly** `StartGate_Bar_UP`, `StartGate_Bar_DOWN` and `StartCollisionPoly`, wide enough for the outer slots (I: otherwise riders 9-12 are not held by the gate). If any sector is missing, `StartGateUp` 0x4E38E0 toggles nothing. Stock tracks would need edited scn/col data, or option B.
5. **Checkpoints**: a Collision ring and a Generic AI graph, each with a `StartNode` and a `FinishNode`. Near the start, the `left/right` and `Ai_left/Ai_right` widths should cover the 12-wide grid (I; the units are unconfirmed). BuddsCreek's AI start node is only about 300. A wider first turn reduces pile-ups. No per-rider racing lines exist.
6. Optional: a Holeshot trigger and `TRG_Podium_1..3`. The podium only uses the top 3.

Editor-built tracks: these go through `TrackEditorPlayLevel` and the park restart table, which allows only 2 + 6 = 8 player starts (types from 0x51D130, 18 × 0x24 table at +0xC4). Races use one Player1 origin plus `startgate_pos`, so this table may not matter for races. The start origin for editor tracks was not traced (see section 4). The editor gate pieces are only as wide as the retail gate.

### Step 5: HUD and results (exe side)
- Change 0x593756 and 0x593A64 from 8 to 12. **First** trace the stride-4 arrays that both loops walk (`[esp+0x1C]` / `[esp+0x18]`); they may be fixed 8-entry structs.
- Replace the single-character rank (`add bl,0x31` at 0x593505) with two-digit formatting using a hook. Without it, ranks 10-12 show `:` `;` `<`.

### Step 6: Sound, physics, particles
- **Engine-sound table**:
  - Move it to a new 12 × 12-byte array. It cannot grow in place: 0x6D3F84 and the 0x6D3FA0 registry follow it.
  - Patch the base and end addresses at 0x4CA352/0x4CA35F, 0x4CB0D0/0x4CB0DD, 0x4CBE1B/0x4CBE29 and 0x4C9EA1/0x4C9EB2.
  - Patch the indexed accesses at 0x4C9ED8, 0x4C9EF3, 0x4C9F06, 0x4C9F2A, 0x4C9F47, 0x4C9F5A, 0x4CA36D, 0x4CA377, 0x4CB0E9 and 0x4CBE35.
  - Replace both `and eax,0x80000007` with a real modulo 12.
- **Pitch table**: copy it to a 12-entry array and repoint the imm32 at 0x4CBDF4 and 0x4CBE4B.
- **Collision loops**: raise 0x4B0604, 0x4B0862, 0x4B0998 and 0x4B0E98 to 12, or to the live count. This depends on 1a. Pair checks per frame go from 28 to 66, which is trivial.
- **CSkater+0x358 pair counters**: if the array really holds 10, riders 10-11 corrupt +0x380/+0x384. Move the counters to an ASI side table keyed by skater number and redirect 0x4ADDFE, 0x4AFE92, 0x4B083B, 0x4B084A and 0x4B0853, plus the clear at 0x4AD313.
- Optional and not needed for offline races: competition table, `-MAXPLAYERS`.

---

## 4. What still has to be figured out

| Question | How to settle it |
|---|---|
| Which +0x4B4/+0x4B8 sites are `Mdl::Skate` and which are other classes (0x4AACA2, 0x4B1767-0x4B17D4, 0x4BD15E, 0x528ACB-0x528B48, 0x52BF63-0x52BF99, 0x53D29D-0x53D303, 0x4B176D, 0x53D2AF) | `mtxre.py dis` and `xref` on each function, tracing where the base register comes from (`[0x6D2C28]` or a known Skate this). Mark each site in `cache_sites.txt` before generating the patch table |
| Which cache-base `lea`/`mov` sites also use other displacements relative to that base (like `[ebx-0x58]`) | Read each such function. Grep for negative displacements after `lea r,[x+0x4B8]` |
| Runtime heap registry count (decides whether 1c is required) | Step 0 logger on `[0x732C50]+0x80` in the menu, paddock, 8-rider race and cutscene |
| Non-indexed users of profile slots +0x14..+0x30 | `mtxre find` for `[reg+0x14]` near Skate+0xDC loads; xref 0x4A0E20/0x4A1100 callers |
| What the +0x420 records and +0x460 array are keyed by (skater id or controller) | Trace 0x487C90 callers; check controller binding with 2 controllers in splitscreen |
| Owner of `this+0x40C[8]` (0x486D70) | xref the callers of 0x486D70/0x486DC0 (ObserveNextSkater 0x4872B0) |
| Size of CSkater+0x358 and what sits at +0x380/+0x384 | Find the CSkater ctor and the readers of +0x380/+0x384 |
| Arrays walked by the HUD loops (0x593440, 0x5938E0) | Trace `[esp+0x1C]` / `[esp+0x18]` back to their source |
| Does any other object type get ids starting at 8, which would collide with skater ids 8-11? | Trace the object-id allocator; log the ids of all objects in a race |
| GameNet per-player tables (THUG `vMAX_PLAYERS=8`) touched by offline drones | Read the net manager code paths from add_skater; test 12 offline with a watchpoint on the net tables |
| Stack frames of 0x4E77A0/0x4E7B90 and the size of the eligible rider pool on a fresh save | Disassemble; count the unlocked riders in a fresh-profile save |
| Emitter registry and container use per bike | Log the 0x61E628/0x633A44 messages with 8 and then 12 bikes kicking up roost |
| Retail start-gate mesh and collision width | Needs a scn/col parser, or an in-game test with option A spacing |
| Units of `left/right` and `Ai_left/Ai_right` versus slot X | Experiment: start 12 riders and watch whether the outer AI swerve or reset |
| Start origin for track-editor tracks (no Restart node in the data) | Trace `TrackEditorPlayLevel` setup and 0x4AD976 (the fallback when no restart exists) |
| Whether the 64-candidate pool and the `ResetCheckpointsTime race_index = 8` sentinel (@0x7417) matter | Script reading plus a test |

Tooling:
- `mtxre.py dis/xref/find` to classify sites. Generate the patch table with a script so every entry has address, original bytes and new bytes.
- `cfuncs.py` to map CFunction hooks.
- `qbdis.py` / `qb_all.txt` for scripts. Remember that token 0x28 is `endif`.
- Implement everything in the MTX Enhanced ASI pattern: compare the original bytes at every site before writing, and refuse the whole patch set if any site mismatches. Do cave and hook rewrites (clear routines, RaceManager methods, `GetRaceSeriesRiderInfo`, `GetUniqueSkaterName`, the modulo-12 sites) in ASI code. Use a single `MaxRiders` setting so 9, 10 and 12 can be tested from the same build.

---

## 5. Risks and test plan

**Risks**
- **A missed cache site.** This is the main risk. Symptoms are silent aliasing of the local player (an AI "being" the player), wrong positions, or a crash on the float at +0x4E4. Classify every site from the patch table, and do not patch blindly by pattern.
- **Patching another class's +0x4B8** by mistake, which corrupts unrelated objects.
- **Heap registry overflow on the first cutscene or Park Editor heap** at 12 riders, even if races work. Test a cutscene and the editor after a race.
- **Infinite loops**: the series pick fill (0x4E7AA8), and the start-slot re-roll if `max_players` is ever below the skater count.
- **Save format**: `current_series_riders` with 12 entries in career saves.
- **Gameplay**: start-gate width, AI corridor width, and first-turn pile-ups on stock tracks.
- **Performance** (I): count idioms fall back to walking the list above 8 riders, adding per-frame list walks. Raise the `cmp [+0x4B4],8` thresholds and the invalid marker if profiling shows cost.

**Test plan**
1. **Baseline (patch loaded, `MaxRiders = 8`).** Every stock mode must behave the same. Record the heap count, the heap usage per rider, and that the logs are clean.
2. **9 riders** (num_riders 9, max_players 9, one test track with 9+ `startgate_pos` entries). This one rider exercises most of the blockers: cache index 8 (aliasing the local player), profile slot 8 (overwrites +0x34), heap index 8 (wrong array), RaceManager slot 8, the 8-row HUD, the engine-sound table, collision. Pair counters and the registry stay in range. Check that:
   - rider 9 has its own model and name, is not the player, and has a valid profile;
   - rider 9 appears in race positions, laps, finish and results, the HUD list and the track map;
   - rider 9 collides with others and has an engine sound with a sensible pitch;
   - restart/reset to start places rider 9 correctly;
   - pause/unpause, `FreeAllRiders` and quitting to the menu with repeated races do not leak heaps (the registry count returns to baseline).
3. **10 and 11 riders.** Specifically exercise the CSkater+0x358 counters (index 10) and registry headroom. Run a cutscene mid-session.
4. **12 riders.**
   - Single race on a modded wide-gate track, then on a stock track with option B spacing.
   - Track-editor track.
   - Series/career: 12-rider roster, standings screen, points, save/load round trip.
   - 30+ consecutive races to catch slow heap or registry leaks.
   - Watch the emitter error messages, missing dust or roost, stolen one-shot SFX in crowded starts, and frame time.
5. **Regression.** 2-player splitscreen and series (4), paddock, ghost race (slot logic in mode 0xABADD230), goal races, park editor and net modes (unchanged caps) must behave as before.

Throughout: run with a debugger or the ASI logging a write watch on `Skate+0x4D8..+0x4E4`, `PlayerProfileManager+0x34..+0x43`, `Mem::Manager+0x80..+0x88` and 0x6D3F84. Any write there from code outside the known writers means a missed site.

