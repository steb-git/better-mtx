// Photo mode filters (photo_fx.cpp). Shader model 3, compiled ahead of time by tools\build_shaders.ps1 into
// photo_shaders.h (fxc from the Windows SDK), so building the plugin doesn't need the shader compiler.
//
// Passes, all drawn as one full-screen quad (clip-space corners, uv 0..1):
//   PS_Down   : scene -> half-size copy (4 taps, a box filter)
//   PS_Blur   : 9-tap Gaussian along cBlur.xy (texel step * radius); run across, then down, twice for wide blurs
//   PS_Final  : scene + blurred copy (+ depth) -> focus blur mix, motion blur ghost, colour grade, vignette, grain

float4 cHalfPixel : register(c0);   // VS: x = -1/width, y = 1/height (D3D9 pixel centres)

struct VsOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };

VsOut VS_Quad(float4 pos : POSITION, float2 uv : TEXCOORD0) {
    VsOut o;
    o.pos = float4(pos.xy + cHalfPixel.xy, 0.0, 1.0);
    o.uv = uv;
    return o;
}

sampler2D sSrc : register(s0);

// A single depth read; source-alpha blending leaves the destination alpha and HUD alone.
float4 cFogRGBA : register(c0);
float4 cFogDepth : register(c1);
float4 PS_ConsoleFog(float2 uv : TEXCOORD0) : COLOR {
    float depth = tex2D(sSrc, uv).r;
    // GS Z=0 sky vertices use full fog gain. INTZ clears to 1, not a finite world distance.
    float startOverZ = depth == 1.0 ? 0.0 : cFogDepth.x + (1.0 - depth) * cFogDepth.y;
    return float4(cFogRGBA.rgb, cFogRGBA.a * saturate(1.0 - startOverZ));
}

// Original PS2: dust and smoke with the GS's whole numbers. It multiplies the alphas and then blends in 8 bits, both rounded down (alpha 128 = opaque),
// so each faint sprite adds less than on the PC, where both are rounded to the nearest. The PC's texture alpha is twice the PS2's, the sprite's is the same.
float4 PS_GsSprite(float4 tint : COLOR0, float2 uv : TEXCOORD0) : COLOR {
    float4 t = tex2D(sSrc, uv);
    float a = floor(floor(t.a * 127.5 + 0.5) * floor(tint.a * 255.0 + 0.5) / 128.0 + 0.002);
    // the card rounds the blend to the nearest: half a step less is rounded down
    return float4(saturate(t.rgb * tint.rgb * 2.0) - 0.49 * 128.0 / 255.0 / max(a, 1.0), a / 128.0);
}

// Exposure e (a factor, 2^stops), shared by photo mode's Exposure and Game Brightness (1.5.1). A plain multiply up to half
// brightness; brighter than that it eases into white by the pixel's strongest channel (white stays white), so skies and sunlit
// dirt keep their colour and detail instead of clipping, as they did with a multiply all the way.
float3 Expose(float3 c, float e) {
    const float k = 0.5;
    float m = max(c.r, max(c.g, c.b)), x = m * e;
    float s = max((e - k) / (1.0 - k), 1.0), u = saturate((x - k) / max(e - k, 0.001));
    return c * (e > 1.0 && x > k ? (k + (x - k) / (1.0 + (s - 1.0) * u)) / m : e);
}

// ---- supersampling: the shrunk picture sharpened (sharpen.cpp) ------------------------------------------
// Each pixel against its four neighbours, less where they differ a lot already: text outlines stay as they are. (By Tsune-Reient, pull request #2)
float4 cSharpen : register(c0);   // xy one pixel, z how much, w 0
float4 PS_Sharpen(float2 uv : TEXCOORD0) : COLOR {
    float4 c = tex2D(sSrc, uv);
    float3 l = tex2D(sSrc, uv - cSharpen.xw).rgb, r = tex2D(sSrc, uv + cSharpen.xw).rgb;
    float3 t = tex2D(sSrc, uv - cSharpen.wy).rgb, b = tex2D(sSrc, uv + cSharpen.wy).rgb;
    float3 low = min(c.rgb, min(min(l, r), min(t, b))), high = max(c.rgb, max(max(l, r), max(t, b)));
    float gain = cSharpen.z * (1.0 - dot(high - low, float3(0.299, 0.587, 0.114)));
    return float4(saturate(c.rgb + gain * (c.rgb - (l + r + t + b) * 0.25)), c.a);
}

// ---- half-size copy ----------------------------------------------------------------------------------
float4 cDown : register(c0);   // xy = one source texel
float4 PS_Down(float2 uv : TEXCOORD0) : COLOR {
    float2 d = cDown.xy * 0.5;
    return 0.25 * (tex2D(sSrc, uv + float2(-d.x, -d.y)) + tex2D(sSrc, uv + float2(d.x, -d.y)) +
                   tex2D(sSrc, uv + float2(-d.x, d.y)) + tex2D(sSrc, uv + float2(d.x, d.y)));
}

// ---- separable blur ------------------------------------------------------------------------------------
float4 cBlur : register(c0);   // xy = step between taps (texels * radius)
float4 PS_Blur(float2 uv : TEXCOORD0) : COLOR {
    const float w0 = 0.2270270, w1 = 0.1945946, w2 = 0.1216216, w3 = 0.0540541, w4 = 0.0162162;
    float2 s = cBlur.xy;
    float4 c = tex2D(sSrc, uv) * w0;
    c += (tex2D(sSrc, uv + s) + tex2D(sSrc, uv - s)) * w1;
    c += (tex2D(sSrc, uv + 2 * s) + tex2D(sSrc, uv - 2 * s)) * w2;
    c += (tex2D(sSrc, uv + 3 * s) + tex2D(sSrc, uv - 3 * s)) * w3;
    c += (tex2D(sSrc, uv + 4 * s) + tex2D(sSrc, uv - 4 * s)) * w4;
    return c;
}

// ---- final picture ---------------------------------------------------------------------------------------
sampler2D sScene : register(s0);
sampler2D sBlurred : register(s1);
sampler2D sDepth : register(s2);   // INTZ depth (raw z/w), when the focus uses depth
sampler2D sGhost : register(s3);   // motion blur: the picture of the frames before

float4 cGrade : register(c0);   // x exposure (multiplier), y contrast, z saturation, w vignette 0..1
float4 cMatR : register(c1);    // colour filter: out.r = dot(rgb, xyz) + w
float4 cMatG : register(c2);
float4 cMatB : register(c3);
float4 cFocus : register(c4);   // x mode (0 none, 1 around a point, 2 by depth), y amount 0..1, zw focus point (uv)
float4 cFocus2 : register(c5);  // x focus distance (depth units), y in-focus range, z near, w far
float4 cMisc : register(c6);    // x grain 0..1, y random seed, z aspect (w/h), w motion blur ghost weight 0..1
float4 cFocus3 : register(c7);  // x in-focus radius (screen heights), y fade width, z letterbox bar height (uv), w debug
float4 cFrame : register(c8);   // x white frame width (picture heights), 0 none; y top shade 0..1; z the game's Contrast

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float4 PS_Final(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float3 c = tex2D(sScene, uv).rgb;
    if (cFocus3.w > 0.5) {   // debug (background test): depth as stripes every 200 inches
        float z = tex2D(sDepth, uv).r;
        float n = cFocus2.z, f = cFocus2.w;
        float dist = n * f / (f - z * (f - n));
        return float4(frac(dist / 200.0), frac(dist / 2000.0), z >= 0.99999 ? 1.0 : 0.0, 1.0);
    }

    // focus blur: how far this pixel is from what's in focus -> mix towards the blurred copy
    if (cFocus.x > 0.5) {
        float off;
        if (cFocus.x > 1.5) {
            float z = tex2D(sDepth, uv).r;
            float n = cFocus2.z, f = cFocus2.w;
            float dist = n * f / (f - z * (f - n));
            off = saturate((abs(dist - cFocus2.x) - cFocus2.y) / max(cFocus2.y * 2.0, 1.0));
        } else {
            float2 d = (uv - cFocus.zw) * float2(cMisc.z, 1.0);
            off = saturate((length(d) - cFocus3.x) / max(cFocus3.y, 0.001));
        }
        float3 b = tex2D(sBlurred, uv).rgb;
        c = lerp(c, b, off * cFocus.y);
    }

    // motion blur: the frames before, faded in (the ghost texture follows the picture over time)
    c = lerp(c, tex2D(sGhost, uv).rgb, cMisc.w);

    // colour: exposure, filter matrix, contrast around mid grey, saturation
    c = Expose(c, cGrade.x);
    if (cFrame.z > 0.0) c = c + saturate(c) * (1.0 - saturate(c)) * (saturate(c) - 0.36) * (2.0 * cFrame.z);   // Punch()
    c = float3(dot(c, cMatR.xyz) + cMatR.w, dot(c, cMatG.xyz) + cMatG.w, dot(c, cMatB.xyz) + cMatB.w);
    c = (c - 0.5) * cGrade.y + 0.5;
    c = lerp(Luma(c).xxx, c, cGrade.z);

    // vignette and top shade: the race vignette's curves (PS_Vignette; user 2026-12-21: the ride's effects in photo
    // mode, preset), with its dither
    if (cGrade.w > 0.0 || cFrame.y > 0.0) {
        float2 v = (uv - 0.5) * float2(cMisc.z, 1.0);
        float s = saturate((length(v) / length(float2(cMisc.z, 1.0) * 0.5) - 0.25) / 0.75);
        float t = saturate(1.0 - uv.y / 0.5);
        float f = (1.0 - cGrade.w * s * s) * (1.0 - cFrame.y * t * t);
        float d = frac(dot(floor(vpos), float2(0.0625, 0.3125)) + 0.1) - 0.5;
        c = c * f + d * 2.0 / 255.0;
    }

    // film grain (cheap hash, changes with the seed)
    if (cMisc.x > 0.0) {
        float h = frac(sin(dot(uv * 1000.0 + cMisc.y, float2(12.9898, 78.233))) * 43758.5453);
        c += (h - 0.5) * 0.18 * cMisc.x;
    }
    // letterbox (2.39:1)
    if (uv.y < cFocus3.z || uv.y > 1.0 - cFocus3.z) c = 0;
    // white frame, as wide on every side
    float2 edge = float2(min(uv.x, 1.0 - uv.x) * cMisc.z, min(uv.y, 1.0 - uv.y));
    if (min(edge.x, edge.y) < cFrame.x) c = 1;
    return float4(saturate(c), 1.0);
}

// ---- panning motion blur (Forza-style shutter): the camera follows the rider during the exposure, so the rider
// stays sharp and everything else smears along the bike's movement (nearer things more). Per pixel: its view-space
// position from the depth buffer (or the rider's depth when there is none), moved by -/+ half the bike's travel
// during the exposure, projected: the streak. Pixels on the rider (an ellipsoid around the bike) don't move, and
// streaks don't pick up rider pixels.
sampler2D sPanDepth : register(s1);
float4 cPan0 : register(c0);   // x tan(hfov/2), y tan(vfov/2), z near, w far
float4 cPan1 : register(c1);   // xyz half the bike's travel during the exposure (view space, inches), w 1 = depth
float4 cPan2 : register(c2);   // xyz rider centre (view space), w the rider's depth (used without a depth buffer)
float4 cPan3 : register(c3);   // ellipsoid axes (view space) divided by their radii
float4 cPan4 : register(c4);
float4 cPan5 : register(c5);
float4 cPan6 : register(c6);   // x longest streak (picture heights), y aspect (w/h), zw the target's size in pixels (PS_RideBlur)
float4 cPan7 : register(c7);   // xy Background Blur: the same streak everywhere off the rider (uv, whole length)

float3 PanViewPos(float2 uv) {
    float z = cPan2.w;
    if (cPan1.w > 0.5) {
        float d = tex2Dlod(sPanDepth, float4(uv, 0, 0)).r;
        z = cPan0.z * cPan0.w / (cPan0.w - d * (cPan0.w - cPan0.z));
    }
    return float3((uv.x * 2.0 - 1.0) * cPan0.x * z, (1.0 - uv.y * 2.0) * cPan0.y * z, z);
}
// The mask's other parts (camera.h RiderMask; user 2026-12-21: "the rider near me ghosts" / "a weird oval area below
// the player that isnt blurred"): the player's ellipsoid stops at the ground under the bike (cMaskGround: xyz world
// up in view space, w the camera's height above that ground; huge in the air), and nearby riders get their own
// (75 in across, 48 up, around their middle), weighted by distance (cMaskOther.w: near 1, far 0).
float4 cMaskGround : register(c14);
float4 cMaskOther[4] : register(c15);     // c15..c18
float4 cMaskOtherUv[4] : register(c19);   // c19..c22: xy on the picture (uv), z radius (picture heights)
float PanRider(float3 p) {
    float3 q = p - cPan2.xyz;
    float e = length(float3(dot(q, cPan3.xyz), dot(q, cPan4.xyz), dot(q, cPan5.xyz)));
    // the ground cut: h = height above the plane 3 in over the bike's origin. Two zones, in inches (cPan3/5.w: the
    // ellipsoid's radii; photo mode's is smaller, and fractions of it cut into the engine there, user 2026-12-21):
    //  * the bike's own footprint (within 14 in across, 34 in along): sharp from 4 in above the plane, so the engine,
    //    pegs and boots stay whole and the ground under it is free even where the depth reads it ~3 in high;
    //  * beside / behind it: from 6 to 12 in above the plane (striped "wings" of sharp dirt beside the boots before).
    float h = dot(cMaskGround.xyz, p) + cMaskGround.w;
    float acrossIn = abs(dot(q, cPan5.xyz)) * cPan5.w, alongIn = abs(dot(q, cPan3.xyz)) * cPan3.w;
    float side = max(smoothstep(12.0, 18.0, acrossIn), smoothstep(30.0, 40.0, alongIn));
    float k = (1.0 - smoothstep(0.8, 1.15, e)) * lerp(saturate(h / 4.0), saturate((h - 6.0) / 6.0), side);    [unroll] for (int i = 0; i < 4; ++i) {
        float3 o = p - cMaskOther[i].xyz;
        float v = dot(o, cMaskGround.xyz);
        float3 h = o - cMaskGround.xyz * v;
        float eo = sqrt(dot(h, h) * (1.0 / 5625.0) + v * v * (1.0 / 2304.0));
        k = max(k, cMaskOther[i].w * (1.0 - smoothstep(0.8, 1.15, eo)));
    }
    return k;
}
bool NearOtherRider(float2 uv, float extra) {
    bool n = false;
    [unroll] for (int i = 0; i < 4; ++i)
        n = n || (cMaskOther[i].w > 0.0 && length((uv - cMaskOtherUv[i].xy) * float2(cPan6.y, 1.0)) < cMaskOtherUv[i].z + extra);
    return n;
}
float2 PanProject(float3 p) {
    p.z = max(p.z, 1.0);
    return float2(0.5 + 0.5 * p.x / (p.z * cPan0.x), 0.5 - 0.5 * p.y / (p.z * cPan0.y));
}
float4 PS_Pan(float2 uv : TEXCOORD0) : COLOR {
    float3 p = PanViewPos(uv);
    float k = PanRider(p);
    float2 m = (PanProject(p - cPan1.xyz) - PanProject(p + cPan1.xyz) + cPan7.xy) * (1.0 - k);
    float len = length(m * float2(cPan6.y, 1.0));
    if (len > cPan6.x) m *= cPan6.x / len;
    float4 c = tex2Dlod(sSrc, float4(uv, 0, 0));
    if (len < 0.0008) return c;
    float4 sum = c * 0.5;
    float wsum = 0.5;
    [loop] for (int i = 0; i < 24; ++i) {
        float2 s = uv + m * ((i + 0.5) / 24.0 - 0.5);
        float w = 1.0 - PanRider(PanViewPos(s));
        sum += tex2Dlod(sSrc, float4(s, 0, 0)) * w;
        wsum += w;
    }
    return sum / wsum;
}

// photo mode's live view: PS_Pan's streak per pixel, for the full-size streak passes (PS_RideComposite)
float4 PS_PanVel(float2 uv : TEXCOORD0) : COLOR {
    float3 p = PanViewPos(uv);
    float k = PanRider(p);
    float2 m = (PanProject(p - cPan1.xyz) - PanProject(p + cPan1.xyz) + cPan7.xy) * (1.0 - k);
    float len = length(m * float2(cPan6.y, 1.0));
    if (len > cPan6.x) m *= cPan6.x / len;
    return float4(m, 0, 1);
}

// ---- Speed Blur while riding (ride_blur.cpp; user 2026-12-21: smooth, lifelike, "like forza horizon / modern
// warfare"): camera motion blur by reprojection. Each pixel's view position (depth) is taken to where the previous
// frame's camera saw it, so every pixel streaks along its own path on screen (nearer = longer, turns and pitch too),
// for a fixed exposure time (cRidePrev.z = exposure / frame time: the same blur at any frame rate). The rider (ellipsoid,
// PanRider) stays sharp, and near the rider the taps that land on it are left out so it doesn't smear into the world.
// Quarter size, two passes (below); output premultiplied (a = how much covers the sharp picture), laid over the
// full-size picture by PS_RideComposite (or blended with ONE, INVSRCALPHA on the copy path).
float4 cRideM0 : register(c9);    // current view -> previous view: rows xyz, translation w
float4 cRideM1 : register(c10);
float4 cRideM2 : register(c11);
float4 cRidePrev : register(c12); // xy previous tan(half fov) across / down, z exposure / frame time
float4 cRideRider : register(c13); // xy rider centre on screen (uv), z its radius (picture heights), w 1 = depth taps near it
// Two short passes at a quarter size (user 2026-12-21: "the motion blur looks noisy that u can see the blur keeping up
// the sides of the texture as you go into faster speeds", and frame dips at full quality on a Radeon 610M): pass 1
// takes up to cRideTaps.x taps along the streak, at most 2.5 pixels apart; pass 2 runs over pass 1's result along the
// same streak, across one gap between its taps, with up to cRideTaps.y taps. Together up to x*y samples (48) for
// fewer texture reads than 10 at half size, and the copies a long streak used to show become a smooth smear.
float4 cRideTaps : register(c24);   // x the most taps along a streak, y 1 = riders kept sharp by their ellipsoids (no stencil marks), zw one full-size pixel (uv)
// this pixel's streak (uv), its length in pixels of this target, and how much it covers the sharp picture; k: rider
bool RideStreak(float2 uv, out float2 m, out float px, out float a, out float k, out float soft) {
    float3 p = PanViewPos(uv);
    k = 0;
    [branch] if (cRideTaps.y > 0.5) k = PanRider(p);
    m = 0; px = 0; a = 0; soft = 0;
    if (k > 0.995) return false;
    float3 q = float3(dot(cRideM0.xyz, p) + cRideM0.w, dot(cRideM1.xyz, p) + cRideM1.w, dot(cRideM2.xyz, p) + cRideM2.w);
    q.z = max(q.z, 1.0);
    float2 prev = float2(0.5 + 0.5 * q.x / (q.z * cRidePrev.x), 0.5 - 0.5 * q.y / (q.z * cRidePrev.y));
    m = (uv - prev) * cRidePrev.z * (1.0 - k);
    // soft limit: long streaks taper towards the longest instead of being cut off
    float len = length(m * float2(cPan6.y, 1.0));
    soft = len * cPan6.x * rsqrt(cPan6.x * cPan6.x + len * len);
    m *= len > 1e-6 ? soft / len : 0.0;
    px = soft * cPan6.w;   // streak length in pixels of this target
    a = saturate((px - 0.5) / 1.5) * (1.0 - k);
    return a > 0.0;
}
// Full-size streaks (user 2026-12-21, on the quarter-size streaks: "the motion blur has a noticeable pixel artifact and
// it becomes too jarring ... a simpler blur formula without having to step down the resolution"). Only the motion is
// worked out small (PS_RideVel: each pixel's streak, a smooth field, filtered when read); the colours come from the
// full-size picture: PS_RideComposite takes up to cRideTaps.x taps along the streak, at full size where they are at
// most 2 pixels apart, else from a soft copy of the picture (sRideMip: half size and smaller, each level an average of
// the one above) whose blur matches the gap between taps, so the taps join into one smooth smear: no blocks, no copies
// and no grain. The soft copy leaves the riders out (their pixels count 0, PS_RideMip0), so they don't smear into the
// world around them.
// Leaves, fences and poles are full of holes: a pixel in a hole took the still motion of the sky or the hill behind it, its neighbour on a leaf the
// long one, and at speed a tree broke up into blocks (user 2026-12-27: "i can still see some pixellation and artifacting when I speed up along the
// trees"). So each takes the motion of what is nearest around it: a tree smears as one. Riders and bikes don't count, they are kept sharp.
sampler2D sVelMask : register(s2);   // as sRideMask
float4 cVelRect : register(c25);
// Clear ahead (user 2026-12-27: "the details infront (not on side) of the rider is not clear"): short streaks round the place one rides towards and on
// the ground this side of it, the full ones from there outwards. xy that place (uv), z how much of the streak goes there, w the picture's shape
float4 cAhead : register(c28);
float AheadKeep(float2 uv) {
    float2 e = uv - cAhead.xy;
    e.x *= cAhead.w / (1.0 + 1.6 * max(e.y, 0.0));      // the way there is wider the nearer it is
    e.y *= e.y > 0.0 ? 0.75 : 1.5;
    return 1.0 - cAhead.z * (1.0 - smoothstep(0.12, 0.46, length(e)));
}
float4 PS_RideVel(float2 uv : TEXCOORD0) : COLOR {
    static const float2 kRound[4] = {float2(-1.1, -0.5), float2(0.5, -1.1), float2(1.1, 0.5), float2(-0.5, 1.1)};
    float2 o = 1.25 / cPan6.zw, at = uv;
    bool box = all(uv > cVelRect.xy - o) && all(uv < cVelRect.zw + o);
    float far1 = cPan0.w / (cPan0.w - cPan0.z);   // the depth's distance from this goes with 1 / how far away it is
    float z = far1 - tex2Dlod(sPanDepth, float4(uv, 0, 0)).r;
    float4 d;
    [unroll] for (int i = 0; i < 4; ++i) d[i] = far1 - tex2Dlod(sPanDepth, float4(uv + kRound[i] * o, 0, 0)).r;
    [branch] if (box) {
        if (tex2Dlod(sVelMask, float4(uv, 0, 0)).a < 0.5 && all(uv > cVelRect.xy) && all(uv < cVelRect.zw)) z = 0;
        [unroll] for (int j = 0; j < 4; ++j) {
            float2 u = uv + kRound[j] * o;
            if (tex2Dlod(sVelMask, float4(u, 0, 0)).a < 0.5 && all(u > cVelRect.xy) && all(u < cVelRect.zw)) d[j] = 0;
        }
    }
    [unroll] for (int e = 0; e < 4; ++e) if (d[e] > z * 1.25) { z = d[e]; at = uv + kRound[e] * o; }
    float2 m; float px, a, k, soft;
    RideStreak(at, m, px, a, k, soft);
    return float4(m * AheadKeep(uv), 0, 1);
}
float4 PS_VelSoft(float2 uv : TEXCOORD0) : COLOR {   // the average of 5 x 5 of them, the middle most
    float2 o = 1.2 / cPan6.zw;
    return (tex2Dlod(sSrc, float4(uv + float2(o.x, o.y), 0, 0)) + tex2Dlod(sSrc, float4(uv + float2(-o.x, o.y), 0, 0)) + tex2Dlod(sSrc, float4(uv + float2(o.x, -o.y), 0, 0)) +
            tex2Dlod(sSrc, float4(uv - o, 0, 0))) * 0.25;
}
// the soft copy's first level (half size): the 4 pixels it covers, riders' pixels left out (premultiplied by the mask).
// sSrc the picture, s1 the mask (alpha 0 on riders), only made inside cRideRect (uv x0 y0 x1 y1: around the riders);
// cRideTaps.zw one full-size pixel (uv). Both sampled linearly.
sampler2D sRideMask : register(s1);
float4 cRideRect : register(c25);
float4 PS_RideMip0(float2 uv : TEXCOORD0) : COLOR {
    [branch] if (all(uv > cRideRect.xy) && all(uv < cRideRect.zw)) {
        float k = tex2Dlod(sRideMask, float4(uv, 0, 0)).a;   // at the corner of the four: how many of them are not a rider's
        [branch] if (k < 0.002) return 0;
        [branch] if (k < 0.998) {
            float2 h = cRideTaps.zw * 0.5;
            const float2 o[4] = {float2(-h.x, -h.y), float2(h.x, -h.y), float2(-h.x, h.y), float2(h.x, h.y)};
            float4 s = 0;
            [unroll] for (int i = 0; i < 4; ++i) {
                float w = tex2Dlod(sRideMask, float4(uv + o[i], 0, 0)).a;
                s += float4(tex2Dlod(sSrc, float4(uv + o[i], 0, 0)).rgb * w, w);
            }
            return s * 0.25;
        }
    }
    return float4(tex2Dlod(sSrc, float4(uv, 0, 0)).rgb, 1.0);   // their common corner: the average of the four
}
// ---- Speed Blur: the world is drawn into a texture of ours (sSrc) and PS_RideComposite writes it to the game's target
// with the streaks, in one full-size pass.
// Smooth Edges (Advanced Display; user 2026-12-21: "smoothen the edges for a bit for 3d models ... sharp edges that
// lights up each pixel"): FXAA (the classic PC version: 4 diagonal half-pixel taps, a 2-4 tap blend along the edge,
// flat areas skip out early) on the world picture before the HUD, so text and menus stay crisp. sSrc must be sampled
// linearly. cFxaa: xy one pixel (uv), z 1 = on.
float4 cFxaa : register(c23);
float4 cRideBright : register(c26);   // x the game brightness (exposure factor) for the redirected picture, 1 = none; y 1 = sDust; z 1 = sLight
// Realistic Lighting on the ground (PS_Relight, half size): rgb light added, a 128 / 255 = the picture as it is, 255 = twice as bright
sampler2D sLight : register(s4);
float3 Relit(float3 c, float4 t) { t = saturate(t); return c * (t.a * (255.0 / 128.0)) + t.rgb; }   // (its numbers have no upper end)
// ...and its relief (z 2): where this pixel's colour is read, a few pixels off
sampler2D sShift : register(s5);
float2 Relief(float2 uv) {
    float2 m = 0;
    [branch] if (cRideBright.z > 1.5) m = (tex2Dlod(sShift, float4(uv, 0, 0)).xy - 128.0 / 255.0) * 16.0 * cFxaa.xy;
    return uv - m;
}
// The light layer is a third of the picture's size: read as it is, it stood in stairs along everything with something else behind it (user 2026-12-27:
// "the farther side looks too lowres ... you can see the pixels"). Where its neighbours differ, only those count that are as far away as this pixel.
float4 cRes : register(c41);         // xy the picture's size, zw one pixel of the light layer (uv)
float4 cSoft : register(c28);        // x the depth's far end, y how soon it starts, z the most (0 off), w the light layer's rows (cRideBright.w its columns, 0: read as it is)
sampler2D sSoftDepth : register(s6);
float NearTo(float2 at) { return cSoft.x - tex2Dlod(sSoftDepth, float4(at, 0, 0)).r; }   // goes by 1 / distance
float4 LightAt(float2 uv) {
    float4 t = tex2Dlod(sLight, float4(uv, 0, 0));
    [branch] if (cRideBright.w > 0.5) {
        float2 n = float2(cRideBright.w, cSoft.w), g = uv * n - 0.5, f = frac(g), one = cRes.zw, at = (floor(g) + 0.5) * one;
        float4 a = tex2Dlod(sLight, float4(at, 0, 0)), b = tex2Dlod(sLight, float4(at + one, 0, 0));
        [branch] if (dot(abs(a - b) + abs(t * 2.0 - a - b), 1.0) > 0.12) {
            float2 px = float2(one.x, 0), py = float2(0, one.y);
            float me = NearTo(uv);
            float4 z = float4(NearTo(at), NearTo(at + px), NearTo(at + py), NearTo(at + one));
            float4 k = float4((1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y) + 0.01;
            k /= abs(z - me) / max(me, 1e-7) + 0.02;
            // (not far off: leaves cut out hard are smoothed there, and light with hard edges drew them again in dots)
            t = lerp((a * k.x + tex2Dlod(sLight, float4(at + px, 0, 0)) * k.y + tex2Dlod(sLight, float4(at + py, 0, 0)) * k.z + b * k.w) / dot(k, 1.0), t, saturate((0.86 - me * cSoft.y) * 5.0 - 3.3));
        }
    }
    return t;
}
float3 RelitAt(float3 c, float2 uv) { [branch] if (cRideBright.z > 0.5) c = Relit(c, LightAt(uv)); return c; }
// Dirt, dust and smoke, drawn into their own layer (premultiplied; rider_mask.cpp) and laid over the streaked world here: they
// never streak with the ground behind them, and don't smear into it (1.5.1).
sampler2D sDust : register(s3);
// A place's own light (looks.cpp; user 2026-12-27: "match the lighting and vibe with the location"): the dark parts up or down, a tint over everything that
// is strongest in the shade, colour, the leaves' green, contrast. What is the same for every pixel is worked out once (MoodConstants, photo_fx.cpp).
float4 cMood2 : register(c29);   // w 0: as it is
float4 cMoodA : register(c37);   // rgb the tint in full light, with the contrast; w the dark parts
float4 cMoodB : register(c38);   // rgb how much more of it in the shade
float4 cMoodG : register(c39);   // rgb the leaves' green; w how much more or less colour they have
float4 cMoodO : register(c42);   // x the colour, y what the contrast adds, z Punch
// Expose() with the parts that only go by the brightness worked out once: x the brightness, y from where it eases (never: 1e9), z 1 / (e - 0.5), w s - 1
float4 cExpo : register(c40);
float3 ExposeC(float3 c) {
    float m = max(c.r, max(c.g, c.b)), x = m * cExpo.x, y = x - 0.5;
    return c * (x > cExpo.y ? (0.5 + y / (1.0 + cExpo.w * saturate(y * cExpo.z))) / m : cExpo.x);
}
// Contrast ([Display] Contrast; user 2026-12-29: "increase the contrast for the visuals of the game globally like the one on the latest photo"): darker
// below 0.36 (about the middle of most tracks), brighter above. Black stays black and white white, nothing is cut off (k up to 0.78). k 0: as it is
float3 Punch(float3 c, float k) { return c + c * (1.0 - c) * (c - 0.36) * (2.0 * k); }
// The race vignette (vignette.cpp) within the last pass; 0 where it isn't wanted. The curves are PS_Vignette's.
float4 cVigA : register(c43);    // x sides, y top, zw from the middle out (uv -> 1 in a corner)
float3 Vig(float3 c, float2 uv) {
    [branch] if (cVigA.x + cVigA.y > 0.0) {
        float s = saturate(length((uv - 0.5) * cVigA.zw) * (1.0 / 0.75) - 0.25 / 0.75), t = saturate(1.0 - 2.0 * uv.y);
        c *= (1.0 - cVigA.x * s * s) * (1.0 - cVigA.y * t * t);
    }
    return c;
}
float3 Mood(float3 c) {
    [branch] if (cMood2.w > 0.5) {
        const float3 w = float3(0.3, 0.59, 0.11);
        float d = saturate(1.0 - dot(c, w));
        c *= 1.0 + cMoodA.w * d * d;
        float leaf = saturate((c.g - max(c.r * 0.97, c.b)) * 9.0);
        c = lerp(dot(c, w).xxx, c, cMoodO.x + cMoodG.w * leaf) * (cMoodA.rgb + cMoodB.rgb * d) * (1.0 + cMoodG.rgb * leaf) + cMoodO.y;
    }
    return c;
}
// The last rounding, to the screen's 256 steps, falls a little differently on each pixel: soft fog and sky without bands (user 2026-12-27: "the weird
// banding/artifacting around the fog"). Less than one step, so nothing to see of it.
float3 Fine(float3 c, float2 vpos) {
    float n = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
    return saturate(c + (n - 0.5) / 255.0);
}
float3 RideOut(float3 c, float2 uv, float2 vpos) {
    [branch] if (cRideBright.y > 0.5) {
        float4 d = tex2Dlod(sDust, float4(uv, 0, 0));
        c = c * (1.0 - d.a) + d.rgb;
    }
    return Fine(Vig(Punch(saturate(ExposeC(Mood(c))), cMoodO.z), uv), vpos);
}
// The same with the dirt lightly smeared along the streak m (uv; px its length in pixels): a third of what the ground gets,
// at most kDustPx pixels (user 2026-12-22, on the unsmeared layer: "the dirt looks too sharp ... can we lightly smear them").
// Three taps find out whether there is any dirt here; only then the other four.
static const float kDustPart = 0.35, kDustPx = 26.0;
float3 RideOutSmear(float3 c, float2 uv, float2 m, float px, float2 vpos, float any) {   // any: 0 = PS_VelMarks found none here
    [branch] if (cRideBright.y > 0.5 && any > 0.0) {
        float want = px * kDustPart;
        [branch] if (want < 1.5) {   // hardly any smear: one look instead of three
            float4 o = tex2Dlod(sDust, float4(uv, 0, 0));
            c = c * (1.0 - o.a) + o.rgb;
        } else {
        float2 st = m * (kDustPart * kDustPx / (kDustPx + want)) / 6.0;   // eases towards the longest; 7 taps
        float4 e = tex2Dlod(sDust, float4(uv - st * 2.5, 0, 0)) + tex2Dlod(sDust, float4(uv + st * 2.5, 0, 0));
        float4 d = tex2Dlod(sDust, float4(uv, 0, 0));
        [branch] if (e.a + d.a + dot(e.rgb + d.rgb, 1.0) > 0.0) {
            d = d * 0.22 + e * 0.09 +
                (tex2Dlod(sDust, float4(uv - st, 0, 0)) + tex2Dlod(sDust, float4(uv + st, 0, 0))) * 0.18 +
                (tex2Dlod(sDust, float4(uv - st * 1.8, 0, 0)) + tex2Dlod(sDust, float4(uv + st * 1.8, 0, 0))) * 0.12;
            c = c * (1.0 - d.a) + d.rgb;
        }
        }
    }
    return Fine(Vig(Punch(saturate(ExposeC(Mood(c))), cMoodO.z), uv), vpos);
}
float FxLuma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
// Far off, a leaf or a twig is smaller than a pixel and the game cuts them out hard: grains, stairs and lone dots (user 2026-12-27: "visible
// fractaling and pixellation around the trees and afar, so maybe we should blur them so edges become even"). The further away, the more a pixel
// is the soft average of those round it; near things and flat areas stay as they are.
float FarOff(float2 uv) {
    float k = 0.0;
    [branch] if (cSoft.z > 0.0) k = saturate(1.0 - (cSoft.x - tex2Dlod(sSoftDepth, float4(uv, 0, 0)).r) * cSoft.y) * cSoft.z;
    return k;
}
float3 Fxaa(float3 rgbM, float2 uv, float2 full) {   // rgbM: what is at uv; full: the pixel itself, for its distance
    float soft = 0.0;
    float2 px = cFxaa.xy;
    float3 cnw = tex2Dlod(sSrc, float4(uv + float2(-0.5, -0.5) * px, 0, 0)).rgb, cne = tex2Dlod(sSrc, float4(uv + float2(0.5, -0.5) * px, 0, 0)).rgb;
    float3 csw = tex2Dlod(sSrc, float4(uv + float2(-0.5, 0.5) * px, 0, 0)).rgb, cse = tex2Dlod(sSrc, float4(uv + float2(0.5, 0.5) * px, 0, 0)).rgb;
    float nw = FxLuma(cnw), ne = FxLuma(cne), sw = FxLuma(csw), se = FxLuma(cse);
    float m = FxLuma(rgbM);
    float lo = min(m, min(min(nw, ne), min(sw, se))), hi = max(m, max(max(nw, ne), max(sw, se)));
    float step = max(0.0625, hi * 0.166);
    [branch] if (hi - lo < step * 0.2) return rgbM;   // no edge here, near or far
    soft = FarOff(full);   // (read only here: read for every pixel it cost the picture several milliseconds)
    [branch] if (hi - lo < step * (1.0 - 0.8 * soft)) return rgbM;
    float3 wide = (cnw + cne + csw + cse) * 0.25;
    [branch] if (soft > 0.5) {   // a wider ring as well: 5 x 5 pixels, falling off
        float3 ring = tex2Dlod(sSrc, float4(uv + float2(1.5, 0.5) * px, 0, 0)).rgb + tex2Dlod(sSrc, float4(uv + float2(-0.5, 1.5) * px, 0, 0)).rgb +
                      tex2Dlod(sSrc, float4(uv + float2(-1.5, -0.5) * px, 0, 0)).rgb + tex2Dlod(sSrc, float4(uv + float2(0.5, -1.5) * px, 0, 0)).rgb;
        return lerp(rgbM, lerp(wide, ring * 0.25, saturate(soft * 2.0 - 1.0) * 0.6), saturate(soft * 1.15));
    }
    float2 dir = float2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) * (0.25 * 0.125), 1.0 / 128.0);
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), -8.0, 8.0) * px;
    float3 a = 0.5 * (tex2Dlod(sSrc, float4(uv + dir * (1.0 / 3.0 - 0.5), 0, 0)).rgb +
                      tex2Dlod(sSrc, float4(uv + dir * (2.0 / 3.0 - 0.5), 0, 0)).rgb);
    float3 b = a * 0.5 + 0.25 * (tex2Dlod(sSrc, float4(uv - dir * 0.5, 0, 0)).rgb +
                                 tex2Dlod(sSrc, float4(uv + dir * 0.5, 0, 0)).rgb);
    float lb = FxLuma(b);
    return lerp(lb < lo || lb > hi ? a : b, wide, soft);
}
float4 PS_Fxaa(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float2 at = Relief(uv);
    return float4(RideOut(RelitAt(Fxaa(tex2Dlod(sSrc, float4(at, 0, 0)).rgb, at, uv), uv), uv, vpos), 1.0);
}
// the redirected picture unchanged but for the brightness (riders' pixels, a frame without streaks)
float4 PS_RideKeep(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float4 c = tex2Dlod(sSrc, float4(Relief(uv), 0, 0));
    return float4(RideOut(RelitAt(c.rgb, uv), uv, vpos), c.a);
}

sampler2D sRideVel : register(s1);   // PS_RideVel's streaks (uv), filtered
sampler2D sRideMip : register(s2);   // the soft copy, premultiplied by the riders' mask, trilinear
// The light layer streaked with the ground, at its own small size, in two passes of 8 taps (64 together; cLitStreak.x 1, then 1 / 8 of the streak).
// Read at three places of a long streak by the full-size pass, as before, sun spots on leaves stood there as rows of dots at speed (user 2026-12-27:
// "i can still see some pixellation and artifacting when I speed up along the trees").
float4 cLitStreak : register(c0);   // y: under this (texels of that layer, squared) all taps would be one; zw its size
float4 PS_LitStreak(float2 uv : TEXCOORD0) : COLOR {
    float2 m = tex2Dlod(sRideVel, float4(uv, 0, 0)).xy * cLitStreak.x, n = m * cLitStreak.zw;
    [branch] if (dot(n, n) < cLitStreak.y) return tex2Dlod(sSrc, float4(uv, 0, 0));
    float4 t = 0;
    [unroll] for (int i = 0; i < 8; ++i) t += tex2Dlod(sSrc, float4(uv + m * ((i + 0.5) / 8.0 - 0.5), 0, 0));
    return t / 8.0;
}
// Where the last pass has something to look for (2026-12-29: three reads for dirt and two for the light's edges at every pixel were 0.55 ms of a Radeon
// 610M, and most of the picture has neither). First, for each of the directions' small pixels, whether any dirt is on the 4 x 4 pixels it stands for...
float4 PS_DustCover(float2 uv : TEXCOORD0) : COLOR {
    float2 o = cFxaa.xy;
    float4 s = tex2Dlod(sSrc, float4(uv - o, 0, 0)) + tex2Dlod(sSrc, float4(uv + float2(o.x, -o.y), 0, 0)) + tex2Dlod(sSrc, float4(uv + float2(-o.x, o.y), 0, 0)) + tex2Dlod(sSrc, float4(uv + o, 0, 0));
    return dot(s, 1.0) > 0.0 ? 1.0 : 0.0;
}
// ... then next to the direction itself: z dirt along the way it is smeared, w the light changes from one of its pixels to the next.
float4 PS_VelMarks(float2 uv : TEXCOORD0) : COLOR {
    float2 m = tex2Dlod(sSrc, float4(uv, 0, 0)).xy;
    float px = length(m * cRes.xy), dust = 0.0, edge = 0.0;
    [branch] if (cRideBright.y > 0.5) {
        float want = px * kDustPart;
        dust = tex2Dlod(sRideMask, float4(uv, 0, 0)).r;
        [branch] if (want >= 1.5) {
            float2 st = m * (kDustPart * kDustPx / (kDustPx + want)) * (2.5 / 18.0);
            [unroll] for (int i = 1; i < 4; ++i) dust += tex2Dlod(sRideMask, float4(uv + st * i, 0, 0)).r + tex2Dlod(sRideMask, float4(uv - st * i, 0, 0)).r;
        }
    }
    [branch] if (cRideBright.w > 0.5 && !(cRideTaps.x < 5.0 && px * cSoft.w * cFxaa.y > 2.5)) {
        float4 lo = tex2Dlod(sLight, float4(uv, 0, 0)), hi = lo;
        [unroll] for (int j = 0; j < 8; ++j) {
            int k = j < 4 ? j : j + 1;
            float4 t = tex2Dlod(sLight, float4(uv + float2(k % 3 - 1, k / 3 - 1) * 1.1 * cRes.zw, 0, 0));
            lo = min(lo, t); hi = max(hi, t);
        }
        edge = dot(hi - lo, 1.0) > 0.035 ? 1.0 : 0.0;
    }
    return float4(m, dust > 0.0 ? 1.0 : 0.0, edge);
}
float4 PS_RideComposite(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float4 way = tex2Dlod(sRideVel, float4(uv, 0, 0));   // (without PS_VelMarks: zw 1, everything looked for)
    float2 m = way.xy;
    float px = length(m * cRes.xy);            // streak length in pixels
    float a = saturate((px - 0.5) / 1.5);      // how much the streak replaces the sharp pixel
    if (cFxaa.w > 0.5) return float4(a, a, a, 1.0);   // background test: the streaks' cover
    float3 c = 0;
    [branch] if (a < 1.0) {   // the sharp pixel only where the streaks don't cover it (most of the frame at speed), and Smooth Edges the same way
        float2 at = Relief(uv);
        c = tex2Dlod(sSrc, float4(at, 0, 0)).rgb;
        [branch] if (cFxaa.z > 0.5 && a < 0.9) c = Fxaa(c, at, uv);
    }
    [branch] if (a > 0.0) {
        float cnt = clamp(ceil(px * 0.5), 2.0, cRideTaps.x);
        float gap = px / cnt;
        float3 sum = 0;
        float w = 0;
        [branch] if (cRideTaps.x < 6.5) {   // riding: up to 6 taps, written out (a loop's own work cost as much as its reads: 0.4 ms on a Radeon 610M)
            float2 st = m / cnt, at = uv - m * 0.5 + st * 0.5;
            float far1 = 0.0;
            [branch] if (gap <= 2.0) far1 = FarOff(uv);   // (far off: always the soft copy, single leaves drew rows of dots; its distance is only read where it counts)
            [branch] if (gap <= 2.0 && far1 < 0.45) {
                sum = tex2Dlod(sSrc, float4(at, 0, 0)).rgb + tex2Dlod(sSrc, float4(at + st, 0, 0)).rgb + tex2Dlod(sSrc, float4(at + st * 2.0, 0, 0)).rgb * step(2.5, cnt) +
                      tex2Dlod(sSrc, float4(at + st * 3.0, 0, 0)).rgb * step(3.5, cnt);
                [branch] if (cnt > 4.5) sum += tex2Dlod(sSrc, float4(at + st * 4.0, 0, 0)).rgb + tex2Dlod(sSrc, float4(at + st * 5.0, 0, 0)).rgb * step(5.5, cnt);
                w = cnt;
            } else {
                float lod = max(log2(gap) - 1.0, 0.0);   // level 0 is half size: one texel covers 2 pixels
                float4 all4 = tex2Dlod(sRideMip, float4(at, 0, lod)) + tex2Dlod(sRideMip, float4(at + st, 0, lod)) + tex2Dlod(sRideMip, float4(at + st * 2.0, 0, lod)) * step(2.5, cnt) +
                              tex2Dlod(sRideMip, float4(at + st * 3.0, 0, lod)) * step(3.5, cnt);
                [branch] if (cnt > 4.5) all4 += tex2Dlod(sRideMip, float4(at + st * 4.0, 0, lod)) + tex2Dlod(sRideMip, float4(at + st * 5.0, 0, lod)) * step(5.5, cnt);
                sum = all4.rgb; w = all4.a;
            }
        } else {   // photo mode: more taps, in a loop
        bool fine = false;
        [branch] if (gap <= 2.0) fine = FarOff(uv) < 0.45;   // (far off: always the soft copy, single leaves drew rows of dots; its distance is only read where it counts)
        [branch] if (fine) {
            [loop] for (float i = 0; i < cnt; ++i)
                sum += tex2Dlod(sSrc, float4(uv + m * ((i + 0.5) / cnt - 0.5), 0, 0)).rgb;
            w = cnt;
        } else {
            float lod = max(log2(gap) - 1.0, 0.0);   // level 0 is half size: one texel covers 2 pixels
            [loop] for (float i = 0; i < cnt; ++i) {
                float4 t = tex2Dlod(sRideMip, float4(uv + m * ((i + 0.5) / cnt - 0.5), 0, lod));
                sum += t.rgb;
                w += t.a;
            }
        }
        }
        [branch] if (w > 0.02) c = lerp(c, sum / w, a);
        else { [branch] if (a >= 1.0) c = tex2Dlod(sSrc, float4(Relief(uv), 0, 0)).rgb; }
    }
    [branch] if (cRideBright.z > 0.5) {
        // on a long streak the light layer has been drawn out the same way (PS_LitStreak): no edges to look for in it
        float4 t;
        [branch] if (cRideTaps.x < 5.0 && px * cSoft.w * cFxaa.y > 2.5 || way.w <= 0.0) t = tex2Dlod(sLight, float4(uv, 0, 0));
        else t = LightAt(uv);
        c = Relit(c, t);
    }
    return float4(RideOutSmear(c, uv, m, px, vpos, way.z), 1.0);
}
// ---- radial speed blur: streaks pointing away from the focus point, none inside its sharp area -----------
float4 cRadial : register(c0);    // xy focus point (uv), z strength 0..1, w aspect (w/h)
float4 cRadial2 : register(c1);   // x sharp radius (picture heights)
float4 PS_Radial(float2 uv : TEXCOORD0) : COLOR {
    float2 dir = uv - cRadial.xy;
    float d = length(dir * float2(cRadial.w, 1.0));
    float amt = saturate((d - cRadial2.x) / 0.45) * cRadial.z;
    float2 st = -dir * amt * (0.12 / 15.0);
    float4 c = 0;
    [unroll] for (int i = 0; i < 16; ++i) c += tex2D(sSrc, uv + st * i);
    return c / 16.0;
}

// ---- motion blur accumulation: ghost = lerp(ghost, scene, w) ---------------------------------------------
float4 cAccum : register(c0);   // x = weight of the new frame
sampler2D sOld : register(s1);
float4 PS_Accum(float2 uv : TEXCOORD0) : COLOR {
    return float4(lerp(tex2D(sOld, uv).rgb, tex2D(sSrc, uv).rgb, cAccum.x), 1.0);
}

// ---- watermark: the logo texture on a quad in a corner, blended over the picture ----------------------------
float4 cLogo : register(c0);   // x 1 = monochrome (grey), y opacity
float4 PS_Logo(float2 uv : TEXCOORD0) : COLOR {
    float4 c = tex2D(sSrc, uv);
    if (cLogo.x > 0.5) c.rgb = Luma(c.rgb).xxx;
    return float4(c.rgb, c.a * cLogo.y);
}

// ---- Soft Shadows (shadows.cpp): the game's rider shadow is a 256x256 on / off mask that darkens the ground by a
// constant colour wherever its alpha passes the alpha test, so its edge is a staircase of shadow texels. This
// replaces the fixed-function colour for that one draw: a disc of samples of the mask, and the ground is darkened in
// proportion. ps_2_0: the game draws it with the fixed-function vertex pipeline.
sampler2D sShadowMask : register(s0);
float4 cShadowColour : register(c0);   // rgb: the game's shadow colour (its texture factor)
float4 cShadowRadius : register(c1);   // xy: disc radius in uv
float4 PS_SoftShadow(float2 uv : TEXCOORD0) : COLOR {
    static const float2 k[12] = {
        float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621),
        float2(0.962, -0.195), float2(0.473, -0.480), float2(0.519, 0.767), float2(0.185, -0.893),
        float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598)
    };
    float a = tex2D(sShadowMask, uv).a * 2.0;
    for (int i = 0; i < 12; ++i) a += tex2D(sShadowMask, uv + k[i] * cShadowRadius.xy).a;
    a *= 1.0 / 14.0;
    return float4(lerp(float3(1, 1, 1), cShadowColour.rgb, a), a);
}
float4 PS_SoftShadowLite(float2 uv : TEXCOORD0) : COLOR {   // while a race gets going: 5 samples
    static const float2 k[4] = {float2(-0.66, -0.28), float2(0.28, -0.66), float2(0.66, 0.28), float2(-0.28, 0.66)};
    float a = tex2D(sShadowMask, uv).a;
    for (int i = 0; i < 4; ++i) a += tex2D(sShadowMask, uv + k[i] * cShadowRadius.xy).a;
    a *= 0.2;
    return float4(lerp(float3(1, 1, 1), cShadowColour.rgb, a), a);
}

// Race vignette (Advanced Display > Vignette; user 2026-12-21: "a vignette effect when in race for that focused look
// ... around the sides (like photomode), and from the top (just like GTA VI)"). Multiplied onto the 3D picture before
// the HUD (blend ZERO / SRCCOLOR: no copy of the picture); pixels it leaves alone are skipped.
float4 cVig : register(c0);   // x sides strength, y top strength, z aspect (w/h), w how far down the top shade reaches
float4 PS_Vignette(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    // sides: darker towards the corners all the way out (r 1 = a corner). No flat part: photo mode's curve levels off
    // before the screen's edge, and that corner where gradient meets flat showed as a ring (user 2026-12-21: "some
    // weird banding from the sides that halos itself")
    float2 v = (uv - 0.5) * float2(cVig.z, 1.0);
    float r = length(v) / length(float2(cVig.z, 1.0) * 0.5);
    float s = saturate((r - 0.25) / 0.75);
    float f = 1.0 - cVig.x * s * s;
    float t = saturate(1.0 - uv.y / cVig.w);
    f *= 1.0 - cVig.y * t * t;                                           // the top shade, eased out downwards
    clip(0.998 - f);
    // a little ordered dither: no bands in the dark gradient on an 8-bit picture
    float d = frac(dot(floor(vpos), float2(0.0625, 0.3125)) + 0.1) - 0.5;
    f = saturate(f + d * 2.0 / 255.0);
    return float4(f, f, f, 1);
}

// ---- Realistic Lighting (lighting.cpp) --------------------------------------------------------------------------
// Bikes, helmets, goggles, boots and pads: a second, additive draw of the same triangles. ps_2_0: the game draws them with the
// fixed-function vertex pipe, which hands over the normal and the position in view space as texture coordinates.
sampler2D sGlossTex : register(s0);
float4 cGlSun : register(c0);      // xyz towards the sun (view space), w sun highlight of this part
float4 cGlSunCol : register(c1);   // rgb
float4 cGlSky : register(c2);      // rgb the level's ambient light, w reflection of this part
float4 cGlUp : register(c3);       // xyz up (view space), w bumps from the texture
float4 cGlTexel : register(c4);    // xy one texel, z rim light of this part
float4 PS_Gloss(float2 uv : TEXCOORD0, float3 n : TEXCOORD1, float3 p : TEXCOORD2) : COLOR {
    const float3 w = float3(0.3, 0.59, 0.11);
    float4 t = tex2D(sGlossTex, uv);
    float l = dot(t.rgb, w);
    float2 b = l - float2(dot(tex2D(sGlossTex, uv + float2(cGlTexel.x, 0)).rgb, w), dot(tex2D(sGlossTex, uv + float2(0, cGlTexel.y)).rgb, w));
    float3 N = normalize(n + float3(b * cGlUp.w, 0));   // scratches, dirt and panel lines break up the shine
    float3 V = normalize(-p);
    float hi = max(t.r, t.b), df = t.r - t.b;   // these textures: grey, yellow, red, blue; green only between them
    // bare metal in these textures is grey and not dark; paint, plastic and rubber keep a clear coat's shine; brown is mud
    float metal = saturate(1.0 - abs(df) * 4.5) * saturate(hi * 1.8 - 0.35);
    float smooth = saturate(0.35 + hi) * (1.0 - saturate(df * 3.0) * saturate(1.7 - hi * 2.6));
    float ndv = saturate(dot(N, V));
    float f = 1.0 - ndv;
    f *= f; f *= f;                                    // stronger at flat angles
    float up = dot(reflect(-V, N), cGlUp.xyz);
    float3 env = lerp(cGlSky.rgb * float3(0.34, 0.30, 0.25), cGlSky.rgb * (1.3 - 0.4 * up), saturate(up * 3.5 + 0.45));   // ground, horizon, sky
    float3 refl = env * (lerp(0.10, 0.75 * t.rgb, metal) + f * 0.80) * smooth * cGlSky.w;
    float h = saturate(dot(N, normalize(cGlSun.xyz + V)));
    float3 sun = cGlSunCol.rgb * pow(h, 26.0) * (0.9 + 0.7 * metal) * smooth * cGlSun.w;
    // rim light (user 2026-12-27: "fresnel rim lighting so our lighting stays sharp"): the edges towards the sun and the sky stand out
    float rim = 1.0 - ndv;
    rim *= rim * rim * cGlTexel.z;
    float3 edge = (cGlSunCol.rgb * saturate(dot(N, cGlSun.xyz) * 0.8 + 0.25) + cGlSky.rgb * 0.35) * (t.rgb * 0.7 + 0.12) * rim;
    return float4((refl + sun + edge) * t.a, t.a);
}

// The ground: the world has no normals in its vertices and its light painted into their colours, so it looks flat. One pass over
// the finished picture, at half size: the surface from the depth buffer, a normal and height map made from the picture's own
// texture, lit by the level's sun, with a highlight, small shadows of the bumps and a sheen of sky at flat angles. Greys
// (asphalt, stone, wet mud) shine more than grass and dry dirt. The full-size pass that writes the world's picture anyway puts
// it on (Relit), moved by the relief (second output). Only below the horizon (photo_fx.cpp cuts the rest off).
// The surface comes from the nearer neighbour on each side (user 2026-12-26: "weird pixels when i zoom out"): derivatives work
// on blocks of 2 x 2 pixels, and a block across the edge of two ground patches got a wrong surface and lost its light, which
// drew the patches' outlines as dark dashes.
sampler2D sReDepth : register(s1);
float4 cRe0 : register(c0);      // xy tan(half fov) across / down, z near * far, w far
float4 cReSun : register(c1);    // xyz towards the sun (view space), w far - near
float4 cReSunCol : register(c2); // rgb, w the top of the pass (uv)
float4 cReSky : register(c3);    // rgb, w relief 0..1
float4 cReUp : register(c4);     // xyz up (view space), w ambient occlusion 0..1
float4 cReHalf : register(c5);   // xy half a pixel of the full-size depth (uv), zw one pixel of this pass (uv)
float4 cReSize : register(c6);   // xy the full-size picture's pixels, zw where a pixel's colour is read beside its middle (between four pixels)
// a half-size pixel's middle is the corner of four depth texels: one of them at its own middle, always the same one
// (rounding picked either neighbour before: a fine grid on the ground)
float3 RePos(float2 uv) {
    uv += cReHalf.xy;
    float z = cRe0.z / (cRe0.w - tex2Dlod(sReDepth, float4(uv, 0, 0)).r * cReSun.w);
    return float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0) * z;
}
float ReRaw(float2 uv) { return tex2Dlod(sReDepth, float4(uv + cReHalf.xy, 0, 0)).r; }
float3 ReAt(float2 uv, float raw) {
    uv += cReHalf.xy;
    return float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0) * (cRe0.z / (cRe0.w - raw * cReSun.w));
}
float ReLum(float2 uv) { return dot(tex2Dlod(sSrc, float4(uv + cReSize.zw, 0, 0)).rgb, float3(0.3, 0.59, 0.11)); }
// 1 where the picture shows this very ground at uv, 0 where something else stands there (a fence, a wheel, a rider): its brightness is
// no bump of the ground. Without this, what is bright had black outlines on the ground round it (user 2026-12-27, Daytona).
float ReSame(float2 uv, float z) {
    float there = cRe0.z / (cRe0.w - tex2Dlod(sReDepth, float4(uv + cReHalf.xy, 0, 0)).r * cReSun.w);
    return step(abs(there - z), 2.0 + z * 0.02);
}
float2 ReUv(float3 p) { return float2(0.5 + 0.5 * p.x / (p.z * cRe0.x), 0.5 - 0.5 * p.y / (p.z * cRe0.y)); }
// Ambient occlusion (user 2026-12-27: "lets add our own ambient occlusion, still while keeping a full 60"): how much of the sky what stands
// within four feet hides, at this pass's size: 8 places round each pixel, near ones for what touches the ground and far ones for hollows, turned
// differently in each of 4 x 4; then the 4 x 4 averaged, only over the same surface (PS_AoBlur). At half this size and averaged across edges it
// was coarse and pulsed with the camera (user 2026-12-27). r how much, g how far away.
sampler2D sAo : register(s2);
// The depth in this size first: ten places all over the full-size one for each pixel cost 3 ms, the memory of it (2026-12-27).
float4 PS_AoDepth(float2 uv : TEXCOORD0) : COLOR { return ReRaw(uv); }
float4 PS_Ao(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float c0 = ReRaw(uv);
    float3 p = ReAt(uv, c0);
    [branch] if (p.z > 3200.0) return float4(0, p.z, 0, 0);
    float2 dx = float2(cReHalf.z, 0), dy = float2(0, cReHalf.w);
    float r1 = ReRaw(uv + dx), l1 = ReRaw(uv - dx), d1 = ReRaw(uv + dy), u1 = ReRaw(uv - dy);
    float4 bend = abs(float4(r1, l1, d1, u1) * 2.0 - float4(ReRaw(uv + dx * 2.0), ReRaw(uv - dx * 2.0), ReRaw(uv + dy * 2.0), ReRaw(uv - dy * 2.0)) - c0);
    bend += float4(step(1.0, uv.x + dx.x * 2.0), step(uv.x - dx.x * 2.0, 0.0), step(1.0, uv.y + dy.y * 2.0), step(uv.y - dy.y * 2.0, 0.0));
    float3 px = bend.x < bend.y ? ReAt(uv + dx, r1) - p : p - ReAt(uv - dx, l1);
    float3 py = bend.z < bend.w ? ReAt(uv + dy, d1) - p : p - ReAt(uv - dy, u1);
    float3 n = cross(px, py);
    n *= rsqrt(max(dot(n, n), 1e-12));
    float2 rad = 1.0 / (p.z * 2.0 * cRe0.xy);
    float2 cell = floor(fmod(vpos, 4.0));
    float turn = frac((cell.x + cell.y * 4.0) * 0.4375 + 0.03) * 6.2832, ts, tc, reach = 0.72 + 0.56 * frac((cell.x + cell.y * 4.0) * 0.618);   // (at the same distances for all, a wheel drew stripes)
    sincos(turn, ts, tc);
    // three reaches: what touches the ground, hollows, and the wide soft shade between banks, trees and houses (user 2026-12-27: "global AO that's not
    // rough and is actually properly blended"). Each eases in and out, so nothing has an edge.
    static const float3 kAo[10] = {float3(0.55, 0.0, 17.0), float3(-0.42, 0.62, 17.0), float3(-0.30, -0.88, 17.0),
                                   float3(0.25, 0.48, 60.0), float3(-0.78, 0.10, 60.0), float3(0.62, -0.72, 60.0),
                                   float3(0.10, 0.60, 170.0), float3(-0.55, -0.50, 170.0), float3(0.90, 0.20, 170.0), float3(-0.45, 0.88, 170.0)};
    float ao = 0.0;
    [unroll] for (int i = 0; i < 10; ++i) {
        float R = kAo[i].z * reach;
        float2 at = uv + float2(kAo[i].x * tc - kAo[i].y * ts, kAo[i].x * ts + kAo[i].y * tc) * min(rad * R, 0.14);
        at = (floor(at / cReHalf.zw) + 0.5) * cReHalf.zw;   // where the depth read there really is: else flat ground has bumps, in stripes
        float3 v = ReAt(at, ReRaw(at)) - p;
        float vv = dot(v, v), rise = max(dot(v, n) - 0.3 - p.z * 0.003, 0.0), away = saturate(1.0 - vv / (R * R * 1.6));
        ao += smoothstep(0.0, 0.70, rise * rsqrt(vv + 1.0)) * away * (2.0 - away);
    }
    ao = (1.0 - exp(-ao * 0.62)) * 0.72;
    return float4(ao * smoothstep(0.0, 1.0, saturate((3200.0 - p.z) * 0.0006)), p.z, 0, 0);
}
float4 PS_AoBlur(float2 uv : TEXCOORD0) : COLOR {   // across, then down (cReHalf.zw the step): eleven, fading out so that all
    // four turns weigh the same; what is thin (a frame, spokes) is met by few of the places and drew stripes beside it with four
    float2 m = tex2Dlod(sSrc, float4(uv, 0, 0)).rg;
    float room = 1.0 / (4.0 + m.y * 0.03 + m.y * m.y * 0.00008), sum = 0.0, w = 0.0;   // (ground seen flat goes far from one pixel to the next)
    [unroll] for (int i = 0; i < 11; ++i) {
        float2 q = tex2Dlod(sSrc, float4(uv + cReHalf.zw * (i - 5.0), 0, 0)).rg;
        float k = saturate(1.5 - abs(q.y - m.y) * room) * min(6.0 - abs(i - 5.0), 4.0);
        sum += q.x * k; w += k;
    }
    return float4(sum / max(w, 0.01), m.y, 0, 0);
}
struct ReOut { float4 lit : COLOR0; float4 shift : COLOR1; };
static const float kMid = 128.0 / 255.0;
ReOut PS_Relight(float2 uv : TEXCOORD0) {
    ReOut o;
    o.lit = float4(0, 0, 0, kMid);
    o.shift = kMid;
    float c0 = ReRaw(uv);
    float3 p = ReAt(uv, c0);
    float fade = saturate((2000.0 - p.z) * 0.0011) * saturate((uv.y - cReSunCol.w) * 12.0);
    [branch] if (fade <= 0.0) return o;
    float2 dx = float2(cReHalf.z, 0), dy = float2(0, cReHalf.w);
    // On each axis the side that goes on in a straight line from here (the raw depth of a flat surface does, exactly). The nearer neighbour,
    // as before, was the wrong one along the edges of the ground's patches and in the picture's last row: no light there, which drew black
    // outlines on the ground (user 2026-12-27, Daytona) and, smeared by Speed Blur, a dark line along the bottom.
    float r1 = ReRaw(uv + dx), l1 = ReRaw(uv - dx), d1 = ReRaw(uv + dy), u1 = ReRaw(uv - dy);
    float4 bend = abs(float4(r1, l1, d1, u1) * 2.0 - float4(ReRaw(uv + dx * 2.0), ReRaw(uv - dx * 2.0), ReRaw(uv + dy * 2.0), ReRaw(uv - dy * 2.0)) - c0);
    float4 outside = float4(step(1.0, uv.x + dx.x * 2.0), step(uv.x - dx.x * 2.0, 0.0), step(1.0, uv.y + dy.y * 2.0), step(uv.y - dy.y * 2.0, 0.0));
    float3 px = bend.x + outside.x < bend.y + outside.y ? ReAt(uv + dx, r1) - p : p - ReAt(uv - dx, l1);
    float3 py = bend.z + outside.z < bend.w + outside.w ? ReAt(uv + dy, d1) - p : p - ReAt(uv - dy, u1);
    float3 n = cross(px, py);
    n *= rsqrt(max(dot(n, n), 1e-12));
    // beside an edge this pixel's own colour is half the other thing's: no bumps there, the light goes on
    bend *= (1.0 - outside) * (p.z * p.z * cReSun.w / cRe0.z);   // inches
    float whole = step(max(max(bend.x, bend.y), max(bend.z, bend.w)), 1.2 + p.z * 0.005);
    // ambient occlusion (PS_Ao): everything but the riders' own pixels takes it
    float ao = tex2Dlod(sAo, float4(uv, 0, 0)).r * cReUp.w;
    o.lit.a = kMid * (1.0 - ao);
    fade *= saturate(dot(n, cReUp.xyz) * 3.0 - 1.1);           // the ground and ramps, not walls, trees and signs
    [branch] if (fade <= 0.0) return o;
    n = normalize(lerp(n, cReUp.xyz, 0.5));                    // the ground's triangles stay unseen in the highlight
    // the height map: brightness, by contrast, so the dirt in a painted shadow has as much shape as in the sun
    float3 c = tex2Dlod(sSrc, float4(uv + cReSize.zw, 0, 0)).rgb;
    float h = dot(c, float3(0.3, 0.59, 0.11)), k = 1.0 / (h + 0.15);
    float hr = ReLum(uv + dx), hl = ReLum(uv - dx), hd = ReLum(uv + dy), hu = ReLum(uv - dy);
    float2 g = float2(hr - hl, hd - hu);
    g = sign(g) * max(abs(g) - 1.6 / 255.0, 0.0) * 0.5 * k;    // one step of the picture's 256 is no bump: it drew contour lines on plain ground
    float near = saturate((1500.0 - p.z) * 0.001) * whole;
    float3 rb = cross(py, n);
    float3 bump = (g.x * rb + g.y * cross(n, px)) / max(dot(px, rb), 1e-4) * near;
    bump *= rsqrt(1.0 + 3.0 * dot(bump, bump)) * 1.5;          // eases towards a longest slope
    float3 N = normalize(n - bump), V = normalize(-p);
    float lit = dot(N - n, cReSun.xyz) * 0.9;
    // relief: the bumps' own shade, from what stands between here and the sun, and hollows a little darker
    float3 t = cReSun.xyz - n * dot(cReSun.xyz, n);
    t *= rsqrt(max(dot(t, t), 1e-4)) * max(1.4, length(px) * 1.5);
    float3 t1 = p + t, t2 = p + t * 2.6;
    float2 ua = ReUv(t1), ub = ReUv(t2);
    float s1 = (ReLum(ua) - h) * k * ReSame(ua, t1.z), s2 = (ReLum(ub) - h) * k * ReSame(ub, t2.z);
    float shade = saturate(max(s1 * 1.6 - 0.12, s2 * 1.3 - 0.22)) * 0.34 + saturate(((hr + hl + hd + hu) * 0.25 - h - 1.0 / 255.0) * k * 1.8) * 0.30;
    lit -= shade * near * cReSky.w;
    // and what stands up covers what is behind it: where the full-size pass reads this pixel's colour
    float up = clamp((h - 0.30) * k, -0.5, 0.5) * 1.5 * saturate((900.0 - p.z) * 0.002) * fade * cReSky.w * whole;
    float2 off = ReUv(p + n * up) - ReUv(p);
    o.shift.xy = kMid + clamp(off * cReSize.xy, -7.5, 7.5) * ReSame(uv - off, p.z) / 16.0;
    float hi = max(c.r, max(c.g, c.b)), lo = min(c.r, min(c.g, c.b));
    float gloss = saturate(1.2 - (hi - lo) / (hi + 0.02) * 2.4) * saturate(h * 3.0) ;   // little in shadows
    float s = saturate(dot(N, normalize(cReSun.xyz + V)));
    s *= s; s *= s; s *= s;
    float f = 1.0 - saturate(dot(N, V));
    f *= f;
    float3 add = (cReSunCol.rgb * (s * s * 0.65 + s * 0.12) + cReSky.rgb * f * f * 0.30) * gloss * (1.0 - shade) * (1.0 - ao);
    // at the most a part of the ground's own light: towards the sun grey sand turned to gold and pale rock to white (user 2026-12-27: "too
    // overexposed"), and the shadows painted on it filled up
    float most = 0.34 * h * (1.0 - 0.7 * smoothstep(0.4, 0.8, h)) + 0.05;
    add *= most / (most + dot(add, float3(0.3, 0.59, 0.11)));
    o.lit = float4(add * fade, (kMid + 0.5 * lit * fade) * (1.0 - ao));
    return o;
}

// ---- sun rays (sun.cpp): the bright sky round the sun, smeared away from it in two passes of 8 taps (together 64) at a sixth
// of the size, then added into the light above. Whatever stands in front of the sky cuts the rays.
float4 cRay0 : register(c0);     // xy the sun (uv), z aspect (w/h), w step along the line to the sun
float4 cRay1 : register(c1);     // rgb the sun's colour, w how much of the painted sky counts
float4 PS_RayMask(float2 uv : TEXCOORD0) : COLOR {
    float sky = step(0.99999, tex2D(sReDepth, uv).r);
    float3 c = tex2D(sSrc, uv).rgb;
    float2 v = (uv - cRay0.xy) * float2(cRay0.z, 1.0);
    float d = length(v), w = saturate(1.0 - d * 1.25);
    float bright = saturate(dot(c, float3(0.3, 0.59, 0.11)) * 2.2 - 0.9) * cRay1.w;
    return float4((c * bright * 0.8 + cRay1.rgb * (0.45 * exp(-d * d * 160.0) + 0.20 * w * w)) * w * w * sky, 1.0);
}
float4 PS_RayBlur(float2 uv : TEXCOORD0) : COLOR {
    float2 m = (cRay0.xy - uv) * cRay0.w;
    float3 c = 0;
    [unroll] for (int i = 0; i < 8; ++i) c += tex2D(sSrc, uv + m * i).rgb * (1.0 - i * 0.075);
    return float4(c / 5.9, 1.0);
}
float4 PS_RayAdd(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float d = frac(dot(floor(vpos), float2(0.0625, 0.3125)) + 0.1) - 0.5;   // no bands in the faint light
    // as through a lens (user 2026-12-26: "like it was shot on the lens so there's some sort of slight rainbow effect"): the red
    // reaches a little further out than the blue, and a faint rainbow ring stands round a sun that shines freely
    float2 v = uv - cRay0.xy;
    float3 c = float3(tex2D(sSrc, cRay0.xy + v * 0.91).r, tex2D(sSrc, uv).g, tex2D(sSrc, cRay0.xy + v * 1.10).b) * cRay1.rgb;
    float x = (length(v * float2(cRay0.z, 1.0)) - 0.33) * 8.0;   // 0..1 across the ring
    float3 ring = x - float3(0.78, 0.50, 0.24);
    ring = exp(-ring * ring * 9.0) - 0.25;                       // over each other, so the colours in between are there too
    c += max(ring, 0.0) * tex2D(sSrc, cRay0.xy + v * 0.30).g * cRay1.w;
    return float4(c + d * 1.5 / 255.0 * step(0.004, c.g), 0.0);
}
// where in the sky the level's sun is painted: the picture's colour in a few directions, a 1 = sky there
float4 PS_SunProbe(float2 uv : TEXCOORD0) : COLOR { return float4(tex2D(sSrc, uv).rgb, step(0.99999, tex2D(sReDepth, uv).r)); }

// ---- water (water.cpp) and wheel tracks (tracks.cpp), drawn into the light above right after PS_Relight, whose constants
// (c0..c6), picture and depth they go on using. Blended: rgb is added, a multiplies what is there (kMid = as it is).
float4 cWoClip[4] : register(c1);    // VS: world -> clip, by columns
float4 cWoView[3] : register(c5);    // VS: world -> view
struct WaOut { float4 pos : POSITION; float4 wp : TEXCOORD0; float3 vp : TEXCOORD1; };
float4 WoPos(float4 p) {
    float4 o = float4(dot(p, cWoClip[0]), dot(p, cWoClip[1]), dot(p, cWoClip[2]), dot(p, cWoClip[3]));
    o.xy += cHalfPixel.xy * o.w;
    return o;
}
float3 WoView(float4 p) { return float3(dot(p, cWoView[0]), dot(p, cWoView[1]), dot(p, cWoView[2])); }
WaOut VS_Water(float4 pos : POSITION, float4 col : COLOR0) {
    WaOut o;
    float4 p = float4(pos.xyz, 1.0);
    o.pos = WoPos(p);
    o.wp = float4(p.xyz, saturate(col.a * 10.6));   // see-through at the shore
    o.vp = WoView(p);
    return o;
}
sampler2D sWave : register(s2);      // xy the slope of small waves, repeats
float4 cWaRight : register(c7);      // the camera's axes (world); w seconds
float4 cWaUp : register(c8);         // w how strong the sun's glitter is
float4 cWaFwd : register(c9);        // w how much is reflected
float4 cWaSun : register(c10);       // xyz towards the sun (view space), w how many steps the reflection is looked for
float4 cWaNear : register(c11);      // xy the middle of the rings (world x, z), z how far they reach, w 1 = there are some
float4 cWaRing[12] : register(c12);  // x, z, radius, strength
float4 cWaMan[3] : register(c28);    // riders near the water: where they stand (view space), w 1 = there
float4 cWaTo : register(c31);        // level, from the camera to them (view space), w how much longer each step is
float4 cWaSide : register(c32);      // level, across the picture (view space), w 1 = sSpray
float4 cWaBody : register(c33);      // the water's own colour where it is deep; w 1 = a swimming pool
float4 cWaDeep : register(c34);      // x 1 / how far one sees into it (inches)
float4 cWaLow : register(c35);       // rgb what stands at the horizon, on the average (SkyLook)
float4 cWaHigh : register(c36);      // rgb the sky
sampler2D sSpray : register(s3);     // the dirt's and the splashes' own layer
float ReZ(float2 uv) { return cRe0.z / (cRe0.w - tex2Dlod(sReDepth, float4(uv, 0, 0)).r * cReSun.w); }
// What the water mirrors, in the light layer's size, as if it lay still: then softened (PS_Blur), and bent by the waves at full size (PS_Water). Looked for with
// the waves in it, tree or sky was decided anew at every small pixel: blocks (user 2026-12-27: "i want them to not be low resolution"). Not cut out where
// something stands in front, so that nothing else gets into it at the edges. a a rider: mirrored more strongly.
float4 PS_WaterMirror(float4 wp : TEXCOORD0, float3 vp : TEXCOORD1) : COLOR {
    float3 N = cReUp.xyz, V = normalize(-vp), R = reflect(-V, N);
    R = normalize(R + cReUp.xyz * max(0.04 - dot(R, cReUp.xyz), 0.0));
    // What can't be seen in the picture is the sky's light, and every change over to that is a soft one: the reflections used to end in
    // hard lines that slid along with the camera (user 2026-12-27: "for the water, it warps sometimes").
    float3 sky = lerp(cWaLow.rgb, cWaHigh.rgb, smoothstep(0.10, 0.50, dot(R, cReUp.xyz)));
    float2 far = R.z > 0.05 ? ReUv(R) : float2(0.5, -4.0);
    float3 c = lerp(sky, tex2Dlod(sSrc, float4(clamp(far, 0.004, 0.996), 0, 0)).rgb, smoothstep(0.0, 0.22, far.y) * smoothstep(-0.12, 0.06, 0.5 - abs(far.x - 0.5)));
    // along the reflection until it goes behind something in the picture
    float t = 4.0 + vp.z * 0.045, was = 0, hit = 0, man = 0;
    [loop] for (int i = 0; i < 12; ++i) {
        if (i >= cWaSun.w) break;
        float3 q = vp + R * t;
        float2 u = ReUv(q);
        if (q.z < 4.0 || abs(u.x - 0.5) > 0.5 || abs(u.y - 0.5) > 0.5) break;
        float d = q.z - ReZ(u);
        if (d > 0.0 && d < (t - was) * 2.0 + 45.0) { hit = 1.0; break; }
        was = t;
        t *= cWaTo.w;
    }
    [branch] if (hit > 0.5) {
        [unroll] for (int k = 0; k < 4; ++k) {
            float m = (was + t) * 0.5;
            float3 q = vp + R * m;
            if (q.z - ReZ(ReUv(q)) > 0.0) t = m; else was = m;
        }
        float3 at = vp + R * t;
        float2 u = ReUv(at);
        // passed behind the edge of something, not met: that edge drawn out would hang there like a curtain
        float met = saturate(1.6 - abs(at.z - ReZ(u)) / (14.0 + at.z * 0.02));
        c = lerp(c, tex2Dlod(sSrc, float4(u, 0, 0)).rgb, met * smoothstep(0.0, 0.20, u.y) * smoothstep(0.0, 0.10, 0.5 - abs(u.x - 0.5)));
    }
    // The riders (user 2026-12-27: "i dont see a reflection of the rider"): too thin for those steps, so each is a picture standing upright where
    // he is. What the reflection meets on it is looked up in the picture itself, with the water he throws up.
    float3 M = reflect(-V, N);
    float ahead = max(dot(M, cWaTo.xyz), 0.02);
    [unroll] for (int j = 0; j < 3; ++j) {
        [branch] if (cWaMan[j].w > 0.5) {
            float s = dot(cWaMan[j].xyz - vp, cWaTo.xyz) / ahead;
            float3 q = vp + M * s, o = q - cWaMan[j].xyz;
            float y = dot(o, cReUp.xyz), x = abs(dot(o, cWaSide.xyz));
            [branch] if (s > 0.0 && x < 130.0 && y < 112.0) {
                float2 u = ReUv(q);
                float in_ = saturate(u.y * 14.0) * saturate((0.5 - abs(u.x - 0.5)) * 14.0) * step(u.y, 1.0);
                float m = in_ * saturate((60.0 - x) * 0.1) * saturate((50.0 - abs(ReZ(u) - q.z)) * 0.12) * saturate(y * 0.25);
                c = lerp(c, tex2Dlod(sSrc, float4(u, 0, 0)).rgb, m);
                man = max(man, m * 0.50);
                [branch] if (cWaSide.w > 0.5) {
                    float4 e = tex2Dlod(sSpray, float4(u, 0, 0)) * (in_ * saturate((130.0 - x) * 0.03));
                    c = c * (1.0 - e.a) + e.rgb;
                    man = max(man, e.a * 0.45);
                }
            }
        }
    }
    return float4(c, man);
}
sampler2D sMirror : register(s0);
// The surface, at full size, straight onto the picture. Blended: rgb is added, a times what is there.
float4 PS_Water(float4 wp : TEXCOORD0, float3 vp : TEXCOORD1, float2 vpos : VPOS) : COLOR {
    float2 uv = (vpos + 0.5) * cReHalf.zw;
    float under = ReZ(uv + cReHalf.xy) - vp.z;                // how far behind the surface the bottom is
    clip(under + 2.0 + vp.z * 0.006);   // something stands in front
    float2 w = tex2D(sWave, wp.xz / 170.0 + cWaRight.w * float2(0.030, 0.019)).xy + tex2D(sWave, wp.zx / 67.0 - cWaRight.w * float2(0.055, 0.034)).xy - 1.0;
    float2 slope = w * 0.075 * saturate(420.0 / vp.z);           // far off they are smaller than a pixel
    float foam = 0;
    [branch] if (cWaNear.w > 0.5 && length(wp.xz - cWaNear.xy) < cWaNear.z) {   // what the wheels stir up
        [unroll] for (int i = 0; i < 12; ++i) {
            float2 o = wp.xz - cWaRing[i].xy;
            float r = length(o), d = (r - cWaRing[i].z) * 0.16, k = exp(-d * d * 0.45) * cWaRing[i].w;
            slope += o / max(r, 1.0) * (cos(d * 3.1) * k * 0.20);
            foam += k * k * saturate(0.4 + w.x * 2.0) * saturate(1.0 - cWaRing[i].z * 0.012);
        }
        slope *= rsqrt(1.0 + dot(slope, slope) * 9.0);       // where many rings meet the picture still holds together
    }
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 N = float3(dot(n, cWaRight.xyz), dot(n, cWaUp.xyz), dot(n, cWaFwd.xyz)), V = normalize(-vp);
    float f = 1.0 - saturate(dot(N, V));
    f = 0.05 + 0.95 * f * f * f * lerp(f, 1.0, 0.35);
    // the mirrored picture, bent by the waves, three times along the way they draw it out
    float3 dn = N - cReUp.xyz;
    float2 bent = uv + float2(dn.x, dn.z) * 0.30, more = float2(0, 0.006 + 0.10 * abs(dn.z));
    float4 mir = tex2Dlod(sMirror, float4(clamp(bent, 0.002, 0.998), 0, 0)) * 0.5 + tex2Dlod(sMirror, float4(clamp(bent + more, 0.002, 0.998), 0, 0)) * 0.25 +
                 tex2Dlod(sMirror, float4(clamp(bent - more, 0.002, 0.998), 0, 0)) * 0.25;
    float3 c = mir.rgb, sky = cWaHigh.rgb;
    float k = max(saturate(f * cWaFwd.w), mir.a);
    // The water itself (user 2026-12-27: "the water doesnt look nice"): the game lays one milky picture over the bottom, as thick at the bank as in
    // the middle. The deeper it is, the more of the water's own dark colour, and the less of that picture.
    float long_ = max(under, 0.0) * length(vp) / vp.z, deep = long_ * dot(V, cReUp.xyz);
    float body = 1.0 - exp(-(deep * 0.75 + long_ * 0.25) * cWaDeep.x);
    // a thin line of foam where it laps against the bank
    float lap = saturate(1.0 - deep * 0.22 + (w.x + w.y) * 0.9) * saturate(1.0 - deep * 0.10) * saturate((900.0 - vp.z) * 0.002);
    float s = saturate(dot(N, normalize(cWaSun.xyz + V)));
    s = pow(s, 240.0) * cWaUp.w;
    k *= wp.w;
    foam = saturate(foam * 0.8) * wp.w;
    float3 add = c * k * (1.0 - foam) + cReSunCol.rgb * s * wp.w + sky * foam * 0.55;
    float keep = (1.0 - k) * (1.0 - foam * 0.6);
    [branch] if (cWaBody.w > 0.5) {   // clear blue, more of it the deeper, with the sun's net of light on the bottom
        float q = 0.50 + 0.35 * saturate(under * 0.012), net = saturate(1.0 - abs(w.x - w.y) * 4.0);
        add += cWaBody.rgb * (q * (1.0 - k) * (0.80 + 0.70 * net * net));
        keep *= 1.0 - q * 0.8;
    } else {
        float q = body * sqrt(wp.w) * 0.94;
        // a little light in the slopes turned to the camera, as waves have
        add += cWaBody.rgb * (q * (1.0 - k) * (1.0 - foam) * (1.0 + (w.x + w.y) * 0.8)) + sky * (lap * 0.10 * wp.w);
        keep *= (1.0 - q) * (1.0 - lap * 0.12);
    }
    // seen from its edge, or from below, there is none of this: a dark line across the picture (user's photos 2026-12-27), the rider twice under water
    float above = saturate(dot(V, cReUp.xyz) * 150.0);
    return float4(add * above, lerp(1.0, keep, above));
}

// Wheel tracks: a ribbon along the way a wheel went, laid on the ground the depth buffer shows (so hollows and bumps the ribbon
// doesn't know keep it). A groove with the tyre's knobs pressed in and soil pushed up at both sides, lit by the level's sun.
struct TrOut { float4 pos : POSITION; float4 a : TEXCOORD0; float4 s : TEXCOORD1; float3 vp : TEXCOORD2; };
TrOut VS_Track(float4 pos : POSITION, float4 a : TEXCOORD0, float4 s : TEXCOORD1) {
    TrOut o;
    float4 p = float4(pos.xyz, 1.0);
    o.pos = WoPos(p);
    o.a = a;                                         // x across -1..1, y inches along it, z how deep (inches), w half its width (inches)
    o.s = float4(WoView(float4(s.xyz, 0.0)), s.w);   // across it; w how fresh
    o.vp = WoView(p);
    return o;
}
float TrHeight(float x, float y, float knobs) {
    float u = abs(x);
    float groove = 1.0 - smoothstep(0.36, 0.56, u), berm = smoothstep(0.44, 0.64, u) * (1.0 - smoothstep(0.66, 1.0, u));
    return berm * 0.55 - groove + groove * knobs * (0.30 * sin((y + u * 2.4) * 1.9) + 0.12 * cos(x * 16.0));
}
float4 PS_Track(float4 a : TEXCOORD0, float4 s : TEXCOORD1, float3 vp : TEXCOORD2, float2 vpos : VPOS) : COLOR {
    float2 uv = (vpos + 0.5) * cReHalf.zw;
    float3 p = RePos(uv), off = p - vp;
    // how much of the track one pixel covers, across (of its half width) and along (inches): far away a pixel is wider than the groove, and
    // which bit of it was hit flickered (user 2026-12-27: "the treads pixellate when afar"). Detail finer than a pixel is averaged away.
    float2 px = max(abs(ddx(a.xy)), abs(ddy(a.xy)));
    float fine = saturate(1.35 - px.x * 2.6);
    // the place on the track of the ground that is really there, not of the ribbon in front of or behind it: the track stays where it is
    // whichever way it is looked at
    a.x += dot(off, s.xyz) / a.w;
    a.y += dot(off, cross(s.xyz, cReUp.xyz));
    float2 rough = tex2Dlod(sWave, float4(a.y * 0.011, a.x * 0.21 + a.y * 0.0007, 0, 0)).xy - 0.5;
    float k = s.w * saturate(2.0 - abs(dot(off, cReUp.xyz)) * 0.14 / (1.0 + vp.z * 0.0005)) * saturate(1.0 - abs(a.x)) * saturate(3.0 - length(off) / (60.0 + vp.z * 0.08));
    k = saturate(k * 6.0) * s.w * saturate((6200.0 - vp.z) * 0.0005);
    clip(k - 0.01);
    float4 o = float4(0.5, 0.5, 0.5, 1.0);
    [branch] if (k >= 0.01) {   // the tread is the dear part
    float x = a.x + rough.x * 0.16, near = saturate(1.6 - vp.z * 0.0014) * saturate(1.5 - px.y * 0.9);   // the knobs only where they can be seen
    float e = max(0.07, px.x * 0.8), deep = a.z * (0.85 + rough.y * 0.9);
    float dx = (TrHeight(x + e, a.y, near) - TrHeight(x - e, a.y, near)) / (2.0 * e * a.w);
    float dy = (TrHeight(x, a.y + 0.35, near) - TrHeight(x, a.y - 0.35, near)) / 0.7;
    float3 side = normalize(s.xyz), n = cReUp.xyz;
    float3 N = normalize(n - (side * dx + cross(side, n) * dy) * deep);
    float h = (TrHeight(x, a.y, near) + TrHeight(x + e * 0.8, a.y, near) + TrHeight(x - e * 0.8, a.y, near)) / 3.0;
    float lit = dot(N - n, cReSun.xyz) * 0.95 - saturate(-h) * min(deep * 0.12, 0.24);
    // Far away, or seen very flat, the shape is finer than a pixel: there a plain dark line, as much of the pixel as the groove fills, instead of nothing
    // (user 2026-12-27: "I also want the tire treads to be visible even when afar, not hidden").
    float line_ = -min(0.12 + deep * 0.07, 0.26) * (1.0 - smoothstep(0.30, 0.95, abs(a.x))) * saturate(1.3 / max(px.x, 0.01));
    lit = lerp(line_, lit, fine * saturate(2.2 - px.y * 0.11));
    // Pressed soil is the ground's own colour, darker and a little warmer, never black (user 2026-12-27: "lets use a color that blends well with the track's
    // color instead of using black"). Drawn at full size onto the picture: twice this times what is there.
    lit = lit < 0.0 ? -0.36 * (1.0 - exp(lit / 0.36)) : lit * 0.8;
    float m = 1.0 + lit * k;
    o.rgb = 0.5 * pow(m, float3(0.86, 1.0, 1.12));
    }
    return o;
}

// Ruts (ruts.cpp): the worn ground's own shape, in the world. First only its depth, then its light, multiplied onto the ground's colours.
float4 cRutVp[4] : register(c0);   // world -> picture
float4 cRutHow : register(c4);     // x 0 the ground as it was, 1 with its grooves, 2 with the soil piled up beside them too; y inches from the camera to which it is worn, z 1 / over how many it gets flatter, w part of the way moved to the camera
float4 cRutCam : register(c5);
struct RutOut { float4 pos : POSITION; float4 a : TEXCOORD0; float4 w : TEXCOORD1; float2 d : TEXCOORD2; };
RutOut VS_Rut(float4 p : POSITION, float4 s : TEXCOORD0, float4 c : COLOR0) {   // s: how far it is up or down, its slopes along x and z, its wall's shadow; c.r: damp
    RutOut o;
    float far = distance(p.xyz, cRutCam.xyz), k = saturate((cRutHow.y - far) * cRutHow.z), seen = saturate((cRutCam.w - far) * 0.0022);
    float4 w = float4(p.x, p.y + (min(s.x + 0.05, 0.0) * min(cRutHow.x, 1.0) + max(s.x - 0.05, 0.0) * saturate(cRutHow.x - 1.0)) * k, p.z, 1.0);
    w.xyz += (cRutCam.xyz - w.xyz) * cRutHow.w;
    o.pos = float4(dot(cRutVp[0], w), dot(cRutVp[1], w), dot(cRutVp[2], w), dot(cRutVp[3], w));
    // its light stays where the hole itself has gone flat (user 2026-12-28: "i cant see them from afar"). Dry ground's ruts are shallower, not paler: that took their depth away (user 2026-12-28).
    float damp = (0.94 + 0.06 * c.r) * (1.0 + 0.90 * saturate(far * cRutHow.z * 0.175 - 0.4));   // (stronger far off, where they are thin and the haze lies over them: user 2026-12-29)
    o.a = float4(saturate(abs(s.x) * 1.6 - 0.08) * seen, s.yz, (0.62 * (1.0 - exp(min(s.x, 0.0) * 0.34)) - saturate(s.x) * 0.12) * damp);   // worked out here: in the pixels its zeros stand in teeth
    o.w = float4(w.xyz, saturate(abs(s.x) * 0.6) * (s.x > 0.0 ? 1.0 : 0.5) * saturate(1.6 - far * cRutHow.z * 0.28));   // (clods only as far as they are larger than a pixel)
    o.d = float2(s.w * damp, saturate(-s.x * 0.22) * c.r);
    return o;
}
// only where it is: for the passes that write depth and stencil
float4 VS_RutZ(float4 p : POSITION, float4 s : TEXCOORD0) : POSITION {
    float far = distance(p.xyz, cRutCam.xyz), k = saturate((cRutHow.y - far) * cRutHow.z);
    float4 w = float4(p.x, p.y + (min(s.x + 0.05, 0.0) * min(cRutHow.x, 1.0) + max(s.x - 0.05, 0.0) * saturate(cRutHow.x - 1.0)) * k, p.z, 1.0);
    w.xyz += (cRutCam.xyz - w.xyz) * cRutHow.w;
    return float4(dot(cRutVp[0], w), dot(cRutVp[1], w), dot(cRutVp[2], w), dot(cRutVp[3], w));
}
float4 PS_RutNone(float4 a : TEXCOORD0) : COLOR { return 0.0; }
float4 cRutSun : register(c0);     // to the sun (world); w: how much its shadows count
float RutNoise(float2 p) {
    float2 i = floor(p), f = p - i;
    f *= f * (3.0 - 2.0 * f);
    float4 h = frac(sin(float4(0.0, 1.0, 57.0, 58.0) + dot(i, float2(1.0, 57.0))) * 437.585);
    return lerp(lerp(h.x, h.y, f.x), lerp(h.z, h.w, f.x), f.y) - 0.5;
}
float4 PS_Rut(float4 a : TEXCOORD0, float4 w : TEXCOORD1, float2 d : TEXCOORD2) : COLOR {   // a: how much of it, slopes, sky lost; w: place, wear; d: shadow, damp
    // clods and crumbs, where it is worn
    float2 at = fmod(w.xz, 4096.0);
    float big = RutNoise(at * 0.42), small_ = RutNoise(at * 1.15 + 7.0), c = big * 0.6 + small_ * 0.6;
    float2 g = a.yz + float2(big + small_, big - small_) * 0.40 * w.w;
    float3 N = normalize(float3(-g.x, 1.0, -g.y));
    // the light says the shape, the clods only roughen it (user 2026-12-28: "i like how the first rut attempt was shaded ... so we can see depth")
    float lit = (dot(N, cRutSun.xyz) - cRutSun.y) * 1.45 + c * 0.18 * w.w;
    lit -= a.w;                                                  // less sky the deeper it is
    lit -= saturate(d.x + c * 0.2 * d.x) * 0.60 * cRutSun.w;     // the wall between it and the sun
    lit = lit < 0.0 ? -0.80 * (1.0 - exp(lit / 0.80)) : min(lit, 0.60);
    float3 damp = lerp(1.0, float3(0.86, 0.80, 0.76), d.y);      // fresh soil from below is dark and damp
    return float4(0.5 * lerp(1.0, pow(max(1.0 + lit, 0.05), float3(0.90, 1.0, 1.10)) * damp, a.x), 1.0);
}
// Clods lying on the ground (litter.cpp), each a lump of 11 points: p its shape, w how far round; s: place and size, c: tint, a a random number; h: the rut or heap under it.
float4 cLitCam : register(c5);     // xyz, w 1 / to how many times its size away one is seen
float4 cLitSun : register(c6);
struct LitterOut { float4 pos : POSITION; float3 c : TEXCOORD0; float4 at : TEXCOORD1; };
LitterOut VS_Litter(float4 p : POSITION, float4 s : TEXCOORD0, float4 c : COLOR0, float h : TEXCOORD1) {
    LitterOut o;
    float far = distance(s.xyz, cLitCam.xyz), size = s.w * 0.58 * saturate(3.0 - 3.0 * far * cLitCam.w / s.w);
    float a = c.a * 255.0, si, co;
    sincos(a * 1.7, si, co);
    float3 q = p.xyz * (1.0 + 0.20 * sin(p.w * 2.3 + a * 3.1)) * float3(1.0 + 0.28 * sin(a * 5.3), 0.80 + 0.22 * sin(a * 2.9), 1.0);
    q = float3(q.x * co - q.z * si, q.y, q.x * si + q.z * co);
    float3 N = normalize(q + float3(0.0, 0.12, 0.0));
    float4 w = float4(s.xyz + q * size, 1.0);
    w.y += h * saturate((cRutHow.x - far) * cRutHow.y);
    o.pos = float4(dot(cRutVp[0], w), dot(cRutVp[1], w), dot(cRutVp[2], w), dot(cRutVp[3], w));
    // as the ruts are lit; dark where it meets the ground
    float lit = 1.14 + (dot(N, cLitSun.xyz) - cLitSun.y) * (0.35 + 0.45 * cLitSun.w) - 0.36 * saturate(0.35 - p.y);
    o.c = 0.5 * clamp(lit, 0.48, 1.50) * c.rgb * (255.0 / 128.0);
    o.at = float4(q * s.w * 1.3 + a, saturate(1.4 - far * cRutHow.y * 0.7));
    return o;
}
float4 PS_Litter(float3 c : TEXCOORD0, float4 at : TEXCOORD1) : COLOR {   // crumbly
    return float4(c * (1.0 + (RutNoise(at.xz + at.y * 0.7) * 0.45 + RutNoise(at.yx * 2.3 + at.z) * 0.30) * at.w), 1.0);
}
// The white water behind a wheel (tracks.cpp WakeBuild), on the water: foam in the middle that breaks up, and the two edges of the wave.
float4 PS_Wake(float4 a : TEXCOORD0, float4 s : TEXCOORD1, float3 vp : TEXCOORD2, float2 vpos : VPOS) : COLOR {
    float2 uv = (vpos + 0.5) * cReHalf.zw;
    clip(ReZ(uv + cReHalf.xy) - vp.z + 3.0 + vp.z * 0.006);
    float x = a.x * a.w;                                                     // inches across
    float2 w = tex2D(sWave, float2(a.y, x) / 61.0).xy + tex2D(sWave, float2(x + 17.0, a.y) / 23.0).xy - 1.0;
    float u = abs(a.x), old = a.z;
    float mid = (1.0 - smoothstep(0.05, 0.75, u)) * (1.0 - old) * (1.0 - old);
    float edge = (u + w.y * 0.16 - 0.74) * 6.5;                              // the edges wander
    edge = exp(-edge * edge) * (1.0 - old) * 0.62;
    float torn = w.x * 1.5 + w.y * 0.9;                                      // holes in it, more and more
    float d = saturate((mid * 1.05 + edge + torn * (0.55 + old * 0.5) - 0.34) * 1.35) * saturate((1.0 - u) * 5.0) * saturate((1.0 - old) * 3.0) * s.w;
    d *= saturate((1700.0 - vp.z) * 0.002);
    clip(d - 0.01);
    float3 white = min(cReSky.rgb * 0.75 + cReSunCol.rgb * 0.45, 0.95);
    return float4(white * d * 0.62, 1.0 - d * 0.68);
}

// Haze (looks.cpp): what lies in a place's air, more of it with the distance, a little on the horizon's sky, brighter towards the sun.
float4 cHaze : register(c7);     // rgb, w the most of it
float4 cHaze2 : register(c8);    // x 1 / how far one sees (inches), y how much on the sky, z the sun's glow in it
// Four depths in each of this pass's pixels (a third of the picture's size): among leaves and fences the average of what is there. One alone made
// blocks of 3 x 3 pixels flicker there when riding fast (user 2026-12-27).
float4 HazeDepths(float2 uv) {
    float2 a = uv + cReHalf.xy - cReHalf.zw * 0.27, b = uv + cReHalf.xy + cReHalf.zw * 0.27;
    return float4(ReZ(a), ReZ(b), ReZ(float2(a.x, b.y)), ReZ(float2(b.x, a.y)));
}
float HazeAt(float4 z, float3 v) {
    float4 h = 1.0 - exp(-max(z - 250.0, 0.0) * cHaze2.x);
    h = z > cRe0.w * 0.98 ? cHaze2.y * saturate(1.0 - abs(dot(v, cReUp.xyz)) * 3.2) : h;
    return dot(h, 0.25) * cHaze.w;
}
float4 PS_Haze(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float3 v = normalize(float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0));
    float h = HazeAt(HazeDepths(uv), v), g = saturate(dot(v, cReSun.xyz));
    g *= g; g *= g;
    return float4((cHaze.rgb + cReSunCol.rgb * g * cHaze2.z) * h, kMid * (1.0 - h));
}

// The haze with Ground Fog (fog.cpp; user 2026-12-27: "volumetric fog on dusty environments or on maps where it would look fitting ... or on the ground
// when they are crossed by the bike"): mist and dust thin out upwards from the ground (sFogGround has its height round the camera), so between two
// places on a line of sight the sum is known exactly: six stretches do, longer ones further off.
sampler2D sFogGround : register(s2); // r the ground's height (parts of 8192 inches), g how much a bike has stirred it; repeats every 6144 inches
sampler2D sFogNoise : register(s3);
float4 cFogX : register(c9);         // the camera's axes in the world; w its place along x (parts of 6144 inches),
float4 cFogY : register(c10);        // its height above the map's lowest (inches),
float4 cFogZ : register(c11);        // its place along z
float4 cFogA : register(c12);        // x mist (1 / inch), y 1 / its height, z dust (1 / inch), w 1 / its height
float4 cFogB : register(c13);        // rgb the dust, w the most there is
float4 cFogC : register(c14);        // xy how far the wind has carried it, z the clouds' size, w how much they show
float4 cFogD : register(c15);        // rgb the mist
// The same air higher up (user 2026-12-27: "the volumetric fog kind of regresses when I go up"): the mist above hugs the ground, a yard deep, so from
// a hill or in a jump there was hardly any. This part thins out slowly with the height, over the whole view; the sum along a line of sight is exact.
float4 cFogT : register(c22);        // x how thick (1 / inch), y 1 / its height, z the camera above its ground (inches)
// Both this and the arenas' beams (PS_Arena) are soft, so they are looked for at half the light layer's size: r how much fog, g how much of it is dust,
// b the beams, a how far away the place is. PS_HazeAir puts them on the picture, each pixel from the neighbours that are as far away as it is.
float AirFar(float z) { return sqrt(saturate(z / 4200.0)); }
float2 FogOf(float z, float3 w, float len, float turn) {
    float to = min(z, 2800.0), t0 = 0.0;
    float2 here = float2(cFogX.w, cFogZ.w), h0 = 0.0, e0 = 0.0;
    float mist = 0.0, dust = 0.0;
    [loop] for (int i = 0; i <= 6; ++i) {   // (six stretches: what is between them, PS_AirSoft evens out)
        float q = i / 6.0, t1 = to * q * (0.25 + 0.75 * q);
        float3 p = w * t1;
        float up = max(cFogY.w + p.y - tex2Dlod(sFogGround, float4(here + p.xz / 6144.0, 0, 0)).r * 8192.0, 0.0);
        float2 h1 = up * cFogA.yw, e1 = exp(-h1), d = h1 - h0;
        if (i > 0) {
            float2 in_ = abs(d) > 0.02 ? (e0 - e1) / d : (e0 + e1) * 0.5;
            float tm = lerp(t0, t1, 0.5 + turn * 0.9);
            float2 at = here + w.xz * tm / 6144.0;
            float stir = tex2Dlod(sFogGround, float4(at, 0, 0)).g;
            float cloud = 1.0 + (tex2Dlod(sFogNoise, float4(at * cFogC.z + cFogC.xy, 0, tm * 0.0012)).r * 2.0 - 1.0) * cFogC.w;
            float part = (t1 - t0) * len * saturate(tm * 0.0035 - 0.12) * saturate((2800.0 - tm) * 0.0014);
            mist += part * (in_.x * cFogA.x * cloud * (1.0 - 0.75 * stir));
            dust += part * (in_.y * cFogA.z * stir * (0.35 + 0.65 * cloud));
        }
        t0 = t1; h0 = h1; e0 = e1;
    }
    float zt = min(z, 9000.0), x = clamp(cFogT.y * w.y * zt, -12.0, 40.0);
    float part2 = abs(x) > 0.02 ? (1.0 - exp(-x)) / x : 1.0 - 0.5 * x;
    float billow = tex2Dlod(sFogNoise, float4((here + w.xz * min(zt, 3000.0) / 6144.0) * cFogC.z * 0.37 + cFogC.xy * 0.6, 0, 1.5)).r * 2.0 - 1.0;
    mist += cFogT.x * exp(-max(cFogT.z, -200.0) * cFogT.y) * part2 * max(zt - 220.0, 0.0) * len * (1.0 + 0.45 * billow);
    return float2((1.0 - exp(-(mist + dust))) * cFogB.w, dust / max(dust + mist, 1e-5));
}
float4 cArLamp : register(c16);  // the arena's lamps: rgb, w how much 0..1
float4 cArAt : register(c17);    // x the camera above the floor (inches), yz 1 / from lamp to lamp, w the beams
float4 cArX : register(c18);     // the camera's axes in the world; w its place along x,
float4 cArY : register(c19);     // how many places a beam is looked for at,
float4 cArZ : register(c20);     // its place along z
float2 LampFrom(float2 xz) {     // from the nearest lamp, -1..1
    float2 g = xz * cArAt.yz;
    g.x += frac(floor(g.y) * 0.5);
    return (frac(g) - 0.5) * 2.0;
}
float LampPool(float2 f) { f = 1.0 - f * f; f *= f; return f.x * f.y; }
float BeamsOf(float z, float3 w, float turn) {   // cones from 1900 inches up, not seen near their lamps (there is none in the game's roof)
    float2 here = float2(cArX.w, cArZ.w), wide = 0.5 / cArAt.yz;
    float most = min(z, 4200.0), n = cArY.w, dt = most / n, t = dt * (turn + 0.5), air = 0;
    [loop] for (int i = 0; i < 8; ++i) {
        if (i >= n) break;
        float3 q = w * t;
        float h = cArAt.x + q.y, s = saturate(1.0 - h / 1900.0) * 430.0 + 70.0;
        float2 f = LampFrom(here + q.xz) * wide;
        air += exp(-dot(f, f) * 1.6 / (s * s)) * saturate(h * 0.01 + 0.6) * (1.0 - smoothstep(650.0, 1300.0, h)) * (500.0 / s);
        t += dt;
    }
    return air * (most / 4200.0 / n * cArAt.w * cArLamp.w);
}
float4 Air(float2 uv, float2 vpos, const bool fog, const bool beams) {
    float z = ReZ(uv);
    float3 ray = float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0);
    float2 cell = floor(fmod(vpos, 4.0));
    float turn = frac((cell.x + cell.y * 4.0) * 0.4375 + 0.03) - 0.5;
    float4 o = float4(0, 0, 0, AirFar(z));
    if (fog) o.xy = FogOf(z, ray.x * cFogX.xyz + ray.y * cFogY.xyz + cFogZ.xyz, length(ray), turn);
    if (beams) o.z = BeamsOf(z, ray.x * cArX.xyz + ray.y * cArY.xyz + cArZ.xyz, turn) * 2.0;
    return o;
}
float4 PS_AirFog(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR { return Air(uv, vpos, true, false); }
float4 PS_AirBeams(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR { return Air(uv, vpos, false, true); }
float4 PS_AirBoth(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR { return Air(uv, vpos, true, true); }
sampler2D sAir : register(s4);       // point sampled
float4 cAirSize : register(c21);     // xy its size, zw one pixel of it (uv)
// The places along a line of sight are read at a different spot in each of 4 x 4 pixels (turn, in Air): the average over just those 16 has nothing left of
// that pattern (before, it lay over the fog as a fine weave). Only of what is as far away.
float4 PS_AirSoft(float2 uv : TEXCOORD0) : COLOR {
    static const float k[5] = {1, 2, 2, 2, 1};
    float4 me = tex2Dlod(sAir, float4(uv, 0, 0));
    float3 sum = 0;
    float w = 0;
    [unroll] for (int y = -2; y <= 2; ++y) [unroll] for (int x = -2; x <= 2; ++x) {
        float4 t = tex2Dlod(sAir, float4(uv + float2(x, y) * cAirSize.zw, 0, 0));
        float q = k[x + 2] * k[y + 2] * saturate(1.15 - abs(t.a - me.a) * 9.0) + 1e-4;
        sum += t.rgb * q;
        w += q;
    }
    return float4(sum / w, me.a);
}
float4 cAirSun : register(c23);      // x how much the sun lights the mist
float4 PS_HazeAir(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float4 z4 = HazeDepths(uv);
    float2 g = uv * cAirSize.xy - 0.5, f = frac(g), at = (floor(g) + 0.5) * cAirSize.zw;
    float4 a0 = tex2Dlod(sAir, float4(at, 0, 0)), a1 = tex2Dlod(sAir, float4(at + float2(cAirSize.z, 0), 0, 0)), a2 = tex2Dlod(sAir, float4(at + float2(0, cAirSize.w), 0, 0)),
           a3 = tex2Dlod(sAir, float4(at + cAirSize.zw, 0, 0));
    float4 far4 = sqrt(saturate(z4 / 4200.0));
    float here = dot(far4, 0.25);
    float4 k = float4((1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y) + 0.02;
    k /= abs(float4(a0.a, a1.a, a2.a, a3.a) - here) + 0.02;
    k /= dot(k, 1.0);
    float3 air = a0.rgb * k.x + a1.rgb * k.y + a2.rgb * k.z + a3.rgb * k.w;
    float3 v = normalize(float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0));
    float h = HazeAt(z4, v), s = saturate(dot(v, cReSun.xyz));
    float s2 = s * s;   // the mist itself lights up in a wide ring round the sun (user 2026-12-27: "make the light that gets hit with the fog more noticeable")
    s = s2 * s2;
    float3 sun = cReSunCol.rgb * s * cHaze2.z;
    float a = air.r;
    return float4((cHaze.rgb + sun) * h * (1.0 - a) + (lerp(cFogD.rgb, cFogB.rgb, air.g) + sun) * a + cArLamp.rgb * (air.b * (0.5 + 0.9 * a))
        + cReSunCol.rgb * (s2 * a * cAirSun.x), kMid * (1.0 - h) * (1.0 - a));
}
// what fog.cpp learns the ground from: the depth (inches), in two parts
float4 PS_DepthProbe(float2 uv : TEXCOORD0) : COLOR {
    float z = saturate(ReZ(uv) / 4096.0) * 65535.0, hi = floor(z / 256.0);
    return float4(hi / 255.0, floor(z - hi * 256.0) / 255.0, 0, 1);
}

// ---- Surface Detail (surface.cpp; user 2026-12-27: "displacement/normal and roughness maps ... metallic maps as well") ---------------------
// In place of the game's own pixel shader of a draw: its colours exactly (one to four textures laid over each other, times the light painted
// into the vertices), and on them the bumps, the shine and the metal of each texture's map (surface_maps.h). ps_2_a: the game draws with the
// fixed-function vertex pipe, which hands over the position (and a rider's normal) in view space as texture coordinates 4 and 5. The bumps
// are turned into the surface by the way position and texture change from pixel to pixel (Mikkelsen 2010), so nothing is needed in the vertices.
sampler2D sSf0 : register(s0);
sampler2D sSf1 : register(s1);
sampler2D sSf2 : register(s2);
sampler2D sSf3 : register(s3);
sampler2D sSm0 : register(s4);
sampler2D sSm1 : register(s5);
sampler2D sSm2 : register(s6);
sampler2D sSm3 : register(s7);
sampler2D sSfClod : register(s9);    // clods and crumbs of a dug up track, 56 inches: rg slope (inches an inch / 4), b height, a how open to the sky
sampler2D sSfGrain : register(s8);   // fine grain and pebbles for what is rough: rg slope, b height
float4 cSfCol[5] : register(c0);     // the game's: each texture's colour; [4].a the mesh's alpha
float4 cSfSun : register(c5);        // xyz towards the sun (view space), w how much the bumps turn the light
float4 cSfSunCol : register(c6);     // rgb, w highlight
float4 cSfSky : register(c7);        // rgb, w reflection
float4 cSfUp : register(c8);         // xyz up (view space), w how deep the displacement is (parts of a texture's width); riders and bikes: how much of the mud's pattern goes by the texture
float4 cSfMix : register(c9);        // xyz: textures 2..4 fade with the vertices' alpha (1) or only their own (0); w the picture's alpha from the vertices'
float4 cSfMix2 : register(c10);      // xy: textures 3, 4 fade like the one before; z alpha from the mesh's, w only the texture's
float4 cSfPart : register(c11);      // riders and bikes: highlight, reflection, rim, bumps of this part; the world: x how much of the closest range's extras, y how far the bumps and the shine go (inches)
// riders and bikes only:
float4 cSfKind : register(c12);      // x a clear coat (paint, a helmet), y how much the roughness map is softened (levels), z how smooth this part is, w bare metal may show
float4 cSfGround : register(c13);    // rgb the light the ground sends back, w how wet the mud is
float4 cSfMud : register(c14);       // rgb the mud (as a texture), w how much of it 0..1
// the world: cSfKind.x how much of a dirt track this is; cSfBike[0], [1] view space -> where on the ground (x, z), [2] the sun there: xy an inch along it, z how much its ray climbs, w the slopes' scale; cSfPart.z the clods' height
float4 cSfBike[3] : register(c15);   // view space -> the mud's pattern (u, v: askew across the bike, so no side of it shows stripes), and how low down it is (1 at the ground)
static const float kFlat = 128.0 / 255.0;
struct SfOne { float3 c; float2 dh; float2 gm; float h; };
// a place's textures a little softer close up (cSfKind.w for the world, looks.h crisp)
float4 SfTex(sampler2D m, float2 uv, float soft, const bool rider) { if (rider) return tex2D(m, uv); else return tex2Dbias(m, float4(uv, 0, soft)); }
float4 SfMap(sampler2D m, float2 uv, const bool soft) { if (soft) return tex2Dbias(m, float4(uv, 0, cSfKind.y)); else return tex2D(m, uv); }
// deep: what stands up hides what is behind it, and throws a small shadow. Seven reads and half the work of the closest range; without it the bumps, the
// clods and the grain are all still there (user 2026-12-28: "those nice looking textures seem to disappear after quite some time": they cost 6 ms a picture
// in the Redwoods, and the 60 fps guard took them away).
float4 Surf(const int N, const bool rider, const bool close, const bool deep_, const bool bike, float4 v, float2 a0, float2 a1, float2 a2, float2 a3, float3 p, float3 n0) {
    const float3 w = float3(0.3, 0.59, 0.11);
    float3 dx = ddx(p), dy = ddy(p), c = cross(dx, dy);       // (always towards the camera: across is right and down is down)
    float cc = rsqrt(max(dot(c, c), 1e-16)), size = 1.0 / cc, id = rsqrt(dot(p, p)), d = 1.0 / id;
    float3 V = p * -id, n = c * cc;
    float inv = cc;
    if (rider) {
        float3 m = normalize(n0);
        n = dot(m, V) < 0.0 ? -m : m;
        inv = 1.0 / max(dot(c, n), size * 0.2);
    }
    float near = rider ? 1.0 : saturate((cSfPart.y - d) * 0.0016), nearer = saturate((560.0 - d) * 0.0035) * cSfPart.x;
    float4 g0 = float4(ddx(a0), ddy(a0)), g1 = 0, g2 = 0, g3 = 0;
    if (deep_ && N > 1) g1 = float4(ddx(a1), ddy(a1));
    if (deep_ && N > 2) g2 = float4(ddx(a2), ddy(a2));
    if (deep_ && N > 3) g3 = float4(ddx(a3), ddy(a3));
    float2 a00 = a0;
    // g: the texture coordinates' change to the next pixel across (xy) and down (zw); size: how big a pixel is there (its area, square inches).
    // A slope of 1 along u rises by as many inches as a whole texture is wide.
    float ground = 0; float2 at = 0;
    float wide = sqrt(size / (abs(g0.x * g0.w - g0.y * g0.z) + 1e-12));
    if (close) {   // displacement: what stands up is seen where it hides what is behind it
        float3 across = cross(n, V);
        // the track itself: clods up to 2.6 inches high. Looked at slantwise one sees the near side of a lump and not what is behind it: two steps
        // down the line of sight into the relief (user 2026-12-27: "more rough and jagged like what we see on real racetracks")
        float vn = max(dot(V, n), 0.28);
        ground = saturate((dot(n, cSfUp.xyz) - 0.5) * 3.0) * cSfKind.x * saturate((700.0 - d) * 0.0025) * cSfPart.x;
        at = float2(dot(cSfBike[0].xyz, p) + cSfBike[0].w, dot(cSfBike[1].xyz, p) + cSfBike[1].w);
        if (deep_) {
        float2 vd = float2(dot(V, cSfBike[0].xyz), dot(V, cSfBike[1].xyz)) * (cSfPart.z * ground / vn);
        float deep = 1.0 - tex2D(sSfClod, at - vd * 0.5).b;
        deep = 1.0 - tex2D(sSfClod, at - vd * deep).b;
        at -= vd * deep;
        float up = ((tex2D(sSm0, a0).a - kFlat) * cSfUp.w * nearer * wide - deep * cSfPart.z * ground) * inv / vn;
        float2 px = float2(dot(dy, across), -dot(dx, across)) * up;
        a0 += g0.xy * px.x + g0.zw * px.y;
        if (N > 1) a1 += g1.xy * px.x + g1.zw * px.y;
        if (N > 2) a2 += g2.xy * px.x + g2.zw * px.y;
        if (N > 3) a3 += g3.xy * px.x + g3.zw * px.y;
        }
    }
    // The textures over each other, and their maps the same way: the slopes are turned into the picture once, by the first texture's lie (the others
    // lie the same way, only closer together or wider). Each on its own cost a third of this shader (2026-12-27).
    float softer = cSfKind.w * near;
    float4 q = SfTex(sSf0, a0, softer, rider), b = SfMap(sSm0, a0, rider);
    float alpha = q.a * (cSfMix.w * v.a + cSfMix2.z * cSfCol[4].a + cSfMix2.w), f = 0;
    SfOne o;
    o.c = q.rgb * cSfCol[0].rgb;
    if (N > 1) {
        q = SfTex(sSf1, a1, softer, rider);
        f = saturate(q.a * lerp(1.0, 2.0 * v.a, cSfMix.x));
        o.c = lerp(o.c, q.rgb * cSfCol[1].rgb, f); b = lerp(b, SfMap(sSm1, a1, rider), f);
    }
    if (N > 2) {
        q = SfTex(sSf2, a2, softer, rider);
        f = lerp(saturate(q.a * lerp(1.0, 2.0 * v.a, cSfMix.y)), f, cSfMix2.x);
        o.c = lerp(o.c, q.rgb * cSfCol[2].rgb, f); b = lerp(b, SfMap(sSm2, a2, false), f);
    }
    if (N > 3) {
        q = SfTex(sSf3, a3, softer, rider);
        f = lerp(saturate(q.a * lerp(1.0, 2.0 * v.a, cSfMix.z)), f, cSfMix2.y);
        o.c = lerp(o.c, q.rgb * cSfCol[3].rgb, f); b = lerp(b, SfMap(sSm3, a3, false), f);
    }
    float2 rise0 = (b.rg - kFlat) * (255.0 / 64.0 * wide);
    float shiny = step(0.5, b.b);
    o.h = b.a - kFlat;
    o.gm = float2(b.b * (255.0 / 127.0) - shiny * (128.0 / 127.0), shiny);
    o.dh = float2(dot(g0.xy, rise0), dot(g0.zw, rise0));
    float fine = 1.0;
    if (close) {   // the game's ground is one small picture over several yards: right in front of the wheel it needs more than it has
        float3 g = tex2D(sSfGrain, a00 * 7.0).rgb - kFlat;
        float k = saturate(2.0 - o.gm.x * 4.0) * (1.0 - o.gm.y) * nearer;
        float2 s = g.rg * (k * 0.75 * 255.0 / 64.0 * wide);
        o.dh += float2(dot(g0.xy, s), dot(g0.zw, s));
        fine = 1.0 + g.b * k * 0.80;
    }
    // the surface tilted by the height's change across and down the picture
    float3 nn = n;
    if (!rider || bike) nn = normalize(n - cross(o.dh.x * dy - o.dh.y * dx, n) * (inv * near * (rider ? cSfPart.w : 1.0)));   // (the rider himself has no bumps: user 2026-12-27, "it looks very sharpened")
    float shade = 1.0;
    if (close) {
        float4 k = tex2D(sSfClod, at);
        float2 sl = (k.rg - kFlat) * (cSfBike[2].w * ground);
        float3 rise = sl.x * cSfBike[0].xyz + sl.y * cSfBike[1].xyz;
        nn = normalize(nn - (rise - n * dot(rise, n)));
        // what stands between here and the sun, looked for an inch and a half and four inches along: the clods' own shadows
        if (deep_) {
        float2 over = float2(tex2D(sSfClod, at + cSfBike[2].xy * 1.5).b, tex2D(sSfClod, at + cSfBike[2].xy * 4.0).b) - k.b - cSfBike[2].z * float2(1.5, 4.0);
        shade = 1.0 - saturate(max(over.x, over.y) * 4.0) * ground * (0.5 / 2.6 * cSfPart.z);
        }
        fine *= lerp(1.0, 0.42 + k.a, ground);
    }
    float3 t = saturate(o.c * 2.0);
    float hi = max(t.r, t.b), df = t.r - t.b, coat = 0, bare = 0, s = 0;   // these textures: grey, yellow, red, blue; green only between them
    if (rider) {
        // how smooth it is there: the part's own, times what its roughness map says; brown is painted mud
        // (few different numbers on purpose, here and below: a ps_2_a shader has 32 constants for all of them)
        s = saturate(cSfKind.z * (0.3 + 1.5 * o.gm.x)) * (1.0 - saturate(df * 4.0) * saturate(1.5 - hi * 2.0));
        coat = cSfKind.x;
        bare = saturate(1.0 - abs(df) * 4.0) * saturate(hi * 2.0 - 0.5) * (1.0 - coat) * (0.5 + 0.5 * o.gm.y) * cSfKind.w;
    }
    float relief = 0;
    if (rider && !bike) {
        // The same mud on the rider (user 2026-12-27: "i just wished it clinged to the rider as well"): it goes by the texture, so it moves with his
        // legs and arms; most of it on boots and trousers, spatters higher up. No bumps on him.
        float3 g1 = tex2D(sSfGrain, a0 * cSfUp.w * 0.5).rgb - kFlat, g2 = tex2D(sSfGrain, a0 * cSfUp.w * 0.25 + 0.3).rgb - kFlat;
        float low = saturate(dot(cSfBike[2].xyz, p) + cSfBike[2].w);
        float mud = saturate((cSfMud.w * (0.5 + 0.75 * min(low, 0.72)) - 0.75 + g2.b + 0.6 * g1.b) * 6.0) * saturate(cSfMud.w * 6.0), film = cSfMud.w * 0.4 * low * (1.0 - mud);
        // lumps: light tops, dark gaps, a thin dark edge; turned to the light like the bike's (user 2026-12-27: "it sometimes look very flat when completely covered")
        float2 sl = (g1.rg * 0.15 + g2.rg * 0.5) * wide;
        nn = normalize(nn - cross(dot(g0.xy, sl) * dy - dot(g0.zw, sl) * dx, n) * (inv * mud));
        o.c = lerp(lerp(o.c, cSfMud.rgb * 0.6, film), cSfMud.rgb * (0.75 + 0.5 * saturate(0.15 * g1.b + 0.5 * g2.b)), mud);
        relief = mud;
        s = lerp(s * (1.0 - film), cSfGround.w * (0.5 + 0.5 * g1.b), mud);
        coat *= 1.0 - mud; bare *= 1.0 - mud;
        t = saturate(o.c * 2.0);
    }
    if (bike) {
        // Mud (dirt.cpp says how much): thrown up from the ground, so most of it low down and under things, in lumps with a shape of their own;
        // a film of dust round them. Its pattern stands still on the bike; on a wheel it goes by
        // the texture and turns with it (user 2026-12-27: "the mud on wheels dont spin with the wheel").
        float2 at = float2(dot(cSfBike[0].xyz, p) + cSfBike[0].w, dot(cSfBike[1].xyz, p) + cSfBike[1].w) + a0 * cSfUp.w;
        float3 g1 = tex2D(sSfGrain, at * 0.5).rgb - kFlat, g2 = tex2D(sSfGrain, at * 0.25 + 0.3).rgb - kFlat, g = g1 * 0.15 + g2 * 0.5;   // (stronger, its lumps were crumbs: user 2026-12-28: "as if it looks like breaded chicken")
        float low = saturate(dot(cSfBike[2].xyz, p) + cSfBike[2].w);
        float raw = cSfMud.w * (0.5 + 0.75 * low - 0.3 * saturate(1.0 - cSfUp.w) * dot(n, cSfUp.xyz)) - 0.75 + g2.b + 0.6 * g1.b * 0.35 + 0.6 * g2.b;
        float mud = saturate(raw * 6.0) * saturate(cSfMud.w * 6.0), film = cSfMud.w * (0.15 + 0.3 * low) * (1.0 - mud);
        float3 rise = (g.r * cSfBike[0].xyz + g.g * cSfBike[1].xyz) * 50.0;
        float2 sl = g.rg * (saturate(cSfUp.w) * 1.3 * wide);   // (a wheel's goes by the texture: without this it had no bumps at all)
        nn = normalize(lerp(nn, n, mud) - (rise - n * dot(rise, n) + cross(dot(g0.xy, sl) * dy - dot(g0.zw, sl) * dx, n) * inv) * mud);
        relief = mud;
        o.c = lerp(lerp(o.c, cSfMud.rgb * 0.6, film), cSfMud.rgb * (0.75 + 0.5 * saturate(g.b)) * (0.6 + 0.4 * saturate(raw * 2.5)), mud);
        o.h *= 1.0 - mud;
        s = lerp(s * (1.0 - film), cSfGround.w * (0.5 + 0.5 * g1.b), mud);
        coat *= 1.0 - mud; bare *= 1.0 - mud;
        t = saturate(o.c * 2.0);
    }
    float3 lit = o.c * v.rgb * (4.0 * fine);             // the game's picture
    float nl = dot(nn, cSfSun.xyz), nu = dot(nn, cSfUp.xyz), ndv = saturate(dot(nn, V)), fr = 1.0 - ndv;
    float tl = nl - dot(n, cSfSun.xyz), tu = nu - dot(n, cSfUp.xyz);                                   // how far the bumps turn it to the sun, and up
    float rl = min(2.0 * ndv * nl - dot(V, cSfSun.xyz), 1.0) - 1.0, ru = 2.0 * ndv * nu - dot(V, cSfUp.xyz);   // what is mirrored there: the sun, the sky or the ground
    float f4 = fr * fr; f4 *= f4;
    if (rider) { float brim = saturate(ndv * 5.0); f4 *= brim; fr *= brim; }   // the very last pixel of an edge: lone white dots along the tyres (user 2026-12-27)
    float3 env = cSfSky.rgb * lerp(0.31, 1.3 - 0.4 * ru, saturate(ru * 3.5 + 0.45));
    if (rider) {
        lit *= clamp(1.0 + tl * 0.75 + tu * (0.25 + 0.35 * relief), 0.35, 1.75);
        if (bike) lit *= 1.0 + o.h * 0.3 * cSfPart.w;
        // under things and low down less of the sky is seen (the engine, the inside of the legs, the wheels' lower half)
        float low = saturate(dot(cSfBike[2].xyz, p) + cSfBike[2].w);
        lit *= 1.0 - 0.45 * low * saturate(0.75 - nu);
        // light from the ground, most of it from below (user 2026-12-27: "can we make the light bounce off to the rider dynamically so it wont end
        // up near black when on a shadow"): the ground's own colour where he is
        lit += t * cSfGround.rgb * (0.6 - 0.3 * nu);
        lit *= 1.0 - 0.3 * bare;
        float ss = s * s;
        // what is mirrored: the ground, a bright horizon, the sky above; the rougher, the softer from one to the other
        env = lerp(cSfGround.rgb * 0.75, cSfSky.rgb * (1.5 - 0.75 * saturate(ru)), saturate(ru * (1.0 + 6.0 * ss) + 0.5));
        float3 front = lerp(0.05 * (s + coat), t, bare);
        lit += env * (front * (0.5 + 0.5 * s) + f4 * (0.25 + 0.75 * coat + 0.5 * bare) * s) * cSfPart.y;
        lit += cSfSunCol.rgb * lerp(1.0, 0.25 + t, bare) * (exp2(rl * (2.0 + 24.0 * ss)) * (0.3 + 1.25 * ss) * s * cSfPart.x);
        lit += (cSfSunCol.rgb * saturate(nl * 0.75 + 0.25) + cSfSky.rgb * 0.3) * (t * 0.75 + 0.15) * (fr * fr * fr * cSfPart.z * (0.5 + o.gm.x));
        return float4(lit, alpha);
    }
    float bright = saturate(dot(v.rgb, w) * 2.4 - 0.3), gl = o.gm.x, metal = o.gm.y;   // the sun reaches here (the light is painted into the vertices)
    lit *= lerp(1.0, shade, 0.35 + 0.65 * bright) * clamp(1.0 + (tl * (0.35 + 0.65 * bright) + tu * (0.3 + 0.65 * ground)) * cSfSun.w, 0.35, 1.8) * (1.0 + (o.h * 0.42 * cSfSun.w - 0.30 * metal) * near);
    float3 tint = lerp(1.0, o.c * 3.4, metal);            // metal mirrors in its own colour
    float sun = exp2(rl * (2.2 + 18.0 * gl * gl)) * bright * cSfSunCol.w * lerp(0.42, 1.0, metal);
    float air = (0.3 + 0.7 * bright) * cSfSky.w * lerp(0.04 + 0.42 * f4, 0.37 + 0.3 * fr, metal);
    float room = saturate(1.25 - dot(lit, w) * 1.1);      // what is bright already gets less of it: pale stone went white
    return float4(lit + (cSfSunCol.rgb * sun + env * air) * tint * (gl * saturate(gl * 2.6) * near * room), alpha);   // soil and grass (little of it): hardly any, they looked wet
}
float4 PS_Surf1(float4 v : COLOR0, float2 a : TEXCOORD0, float3 p : TEXCOORD4) : COLOR { return Surf(1, false, false, false, false, v, a, 0, 0, 0, p, 0); }
float4 PS_Surf2(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float3 p : TEXCOORD4) : COLOR { return Surf(2, false, false, false, false, v, a, b, 0, 0, p, 0); }
float4 PS_Surf3(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float3 p : TEXCOORD4) : COLOR { return Surf(3, false, false, false, false, v, a, b, c, 0, p, 0); }
float4 PS_Surf4(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float2 e : TEXCOORD3, float3 p : TEXCOORD4) : COLOR { return Surf(4, false, false, false, false, v, a, b, c, e, p, 0); }
float4 PS_Surf1C(float4 v : COLOR0, float2 a : TEXCOORD0, float3 p : TEXCOORD4) : COLOR { return Surf(1, false, true, true, false, v, a, 0, 0, 0, p, 0); }
float4 PS_Surf1L(float4 v : COLOR0, float2 a : TEXCOORD0, float3 p : TEXCOORD4) : COLOR { return Surf(1, false, true, false, false, v, a, 0, 0, 0, p, 0); }
float4 PS_Surf2C(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float3 p : TEXCOORD4) : COLOR { return Surf(2, false, true, true, false, v, a, b, 0, 0, p, 0); }
float4 PS_Surf2L(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float3 p : TEXCOORD4) : COLOR { return Surf(2, false, true, false, false, v, a, b, 0, 0, p, 0); }
float4 PS_Surf3C(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float3 p : TEXCOORD4) : COLOR { return Surf(3, false, true, true, false, v, a, b, c, 0, p, 0); }
float4 PS_Surf3L(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float3 p : TEXCOORD4) : COLOR { return Surf(3, false, true, false, false, v, a, b, c, 0, p, 0); }
float4 PS_Surf4C(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float2 e : TEXCOORD3, float3 p : TEXCOORD4) : COLOR { return Surf(4, false, true, true, false, v, a, b, c, e, p, 0); }
float4 PS_Surf4L(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float2 e : TEXCOORD3, float3 p : TEXCOORD4) : COLOR { return Surf(4, false, true, false, false, v, a, b, c, e, p, 0); }
float4 PS_SurfR1(float4 v : COLOR0, float2 a : TEXCOORD0, float3 p : TEXCOORD4, float3 n : TEXCOORD5) : COLOR { return Surf(1, true, false, false, false, v, a, 0, 0, 0, p, n); }
float4 PS_SurfR2(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float3 p : TEXCOORD4, float3 n : TEXCOORD5) : COLOR { return Surf(2, true, false, false, false, v, a, b, 0, 0, p, n); }
float4 PS_SurfB1(float4 v : COLOR0, float2 a : TEXCOORD0, float3 p : TEXCOORD4, float3 n : TEXCOORD5) : COLOR { return Surf(1, true, false, false, true, v, a, 0, 0, 0, p, n); }
float4 PS_SurfB2(float4 v : COLOR0, float2 a : TEXCOORD0, float2 b : TEXCOORD1, float3 p : TEXCOORD4, float3 n : TEXCOORD5) : COLOR { return Surf(2, true, false, false, true, v, a, b, 0, 0, p, n); }

// With Surface Detail the pass over the picture has only the ambient occlusion left to do: the bumps and the shine are in the draws.
// Bright ground and walls throw light back into their own corners: less of it there.
// The occlusion's second blur (PS_AoBlur, downwards) is done here as well: a pass less.
float4 PS_RelightAo(float2 uv : TEXCOORD0) : COLOR {
    float2 m = tex2Dlod(sAo, float4(uv, 0, 0)).rg;
    float room = 1.0 / (4.0 + m.y * 0.03 + m.y * m.y * 0.00008), sum = m.x * 4.0, w = 4.0;
    [unroll] for (int i = 0; i < 11; ++i) if (i != 5) {
        float2 q = tex2Dlod(sAo, float4(uv + cReHalf.zw * (i - 5.0), 0, 0)).rg;
        float k = saturate(1.5 - abs(q.y - m.y) * room) * min(6.0 - abs(i - 5.0), 4.0);
        sum += q.x * k; w += k;
    }
    float ao = sum / w * cReUp.w;
    return float4(0, 0, 0, kMid * (1.0 - ao * (1.0 - 0.45 * ReLum(uv))));
}

// ---- Pockets of light (looks.cpp; user 2026-12-27, Redwoods: "lets add some pockets of light around so it really looks like a natural park"):
// sun through the gaps of the leaves. The gaps are a repeating picture (sGaps) seen along the sun's direction, so a spot lies on the ground, a
// trunk or a rock where a beam through that gap would, and the beam itself shows in the air between.
sampler2D sGaps : register(s2);
float4 cDapA : register(c7);     // xyz where in that picture (u) a place in view space is, w the camera's own
float4 cDapB : register(c8);     // ... v
float4 cDapCol : register(c9);   // rgb the sunlight, w how much brighter it makes what it falls on
float4 cDapAir : register(c10);  // x the beams, y how far they are looked for (inches), z how soft the spots are, w how far off they end
float4 PS_Dapple(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float z = ReZ(uv + cReHalf.xy);
    float3 v = float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0);
    float2 cell = floor(fmod(vpos, 4.0));
    float far = min(z, cDapAir.y), step1 = far / 10.0, t = step1 * frac((cell.x + cell.y * 4.0) * 0.4375 + 0.06), air = 0;
    float2 way = float2(dot(v, cDapA.xyz), dot(v, cDapB.xyz)), start = float2(cDapA.w, cDapB.w);
    float lod = cDapAir.z > 0.5 ? 3.2 : 4.6;     // (soft, or the places read, turned in each of 4 x 4, show as a crosshatch)
    [unroll] for (int i = 0; i < 10; ++i) air += tex2Dlod(sGaps, float4(start + way * (t + step1 * i), 0, lod)).r;
    float to = saturate(dot(normalize(v), cReSun.xyz));
    air *= (far / cDapAir.y) / 10.0 * cDapAir.x * (0.30 + 0.70 * to * to);
    return float4(cDapCol.rgb * air, kMid);
}
// ---- The sun on the world (sun_map.cpp, looks.cpp), at full size straight onto the picture: in the light layer, a third of the size, one saw its pixels
// far off (user 2026-12-27: "the light pockets were so low res on afar"). What it returns multiplies the picture, 0.5 = as it is.
//  * Shadows of ramps, blocks, trees and buildings: the world's depth seen from the sun, fine round the camera, coarse further out. Reading such a map
//    compares: 1 lit .. 0 behind something, between four of its pixels already smooth.
//  * The pockets of light, sharp near by, softer the further away, never in steps (sGaps' smaller levels go by the size of a pixel there).
sampler2D sSunSmall : register(s0);   // the picture, small: how bright it is here already
sampler2D sSunNear : register(s3);
sampler2D sSunFar : register(s4);
float4 cShNear[3] : register(c11);    // a place in view space -> across, down, depth
float4 cShFar[3] : register(c14);
float4 cShade : register(c17);        // rgb what is left in the shade, w how much of it there is 0..1
float4 cShadeK : register(c18);       // x half of the shade's soft edge (parts of the near map), y the far map's, z how far off it ends (inches), w 1 = eight places, 0 = four
float4 cShBias : register(c19);       // xy how far a surface has to be behind another (depth), near and far; zw a pixel of sSunFirst
sampler2D sSunFirst : register(s5);   // PS_SunFirst's
//  * Under trees, on every track (user 2026-12-28: "can we also apply the same leaf shadow logic on places where its covered in trees?"): leaves stand in
//    the map as a chess board (PS_SunCut), so two places one pixel apart are always half lit together, all round. No edge of anything solid is.
//    There the light comes through the leaves' picture instead of being half a shadow.
sampler2D sLeaves : register(s6);
float4 cLeaf : register(c20);         // x how often the leaves' picture repeats in cDapA / B's length (whole), y how deep the shade between is, 0 = no picture; z softer on the riders (levels), w how deep in the shade of a wood they are between its pockets
float4 cRider : register(c21);        // PS_SunRider: x how much the shade counts, y the pockets, zw two pixels of the picture
// x how much of the sun, y how sure it is that leaves are in its way
float2 SunSeen(sampler2D map, float3 q, float r) {
    static const float2 k[4] = {float2(-0.87, 0.25), float2(0.87, -0.25), float2(0.25, 0.87), float2(-0.25, -0.87)};
    static const float kPx = 1.0 / 2048.0;   // sun_map.cpp
    q.x -= kPx * 0.5;
    float4 a, b;
    a.x = tex2Dlod(map, float4(q.xy + k[0] * r, q.z, 0)).r; a.y = tex2Dlod(map, float4(q.xy + k[1] * r, q.z, 0)).r;
    a.z = tex2Dlod(map, float4(q.xy + k[2] * r, q.z, 0)).r; a.w = tex2Dlod(map, float4(q.xy + k[3] * r, q.z, 0)).r;
    float s = dot(a, 1.0);
    [branch] if (cShadeK.w + cLeaf.y > 0.1 && s > 0.02 && s < 3.98) {   // on an edge, or leaves: a closer look
        q.x += kPx;
        b.x = tex2Dlod(map, float4(q.xy + k[0] * r, q.z, 0)).r; b.y = tex2Dlod(map, float4(q.xy + k[1] * r, q.z, 0)).r;
        b.z = tex2Dlod(map, float4(q.xy + k[2] * r, q.z, 0)).r; b.w = tex2Dlod(map, float4(q.xy + k[3] * r, q.z, 0)).r;
        float4 off = abs(a + b - 1.0) * 0.5;
        return float2((s + dot(b, 1.0)) * 0.125, saturate((0.36 - max(max(off.x, off.y), max(off.z, off.w))) * 6.0));
    }
    return float2(s * 0.25, 0.0);
}
// x how much shade, y how much of a pocket of light there is
float2 SunFacts(float2 uv, float soft, float lum) {   // lum: how bright the picture is there: what is dark has no sun to lose, what is bright none to win (0.5: all of it)
    float z = ReZ(uv);
    float3 v = float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0);
    float4 p = float4(v * z, 1.0);
    float2 o = 0.0;
    float leafy = 0.0;
    [branch] if (z < cRe0.w * 0.98) {
        [branch] if (cShade.w > 0.0 && z < cShadeK.z && (lum > 0.05 || cLeaf.y * cDapCol.w > 0.0)) {
            float2 lit = float2(1.0, 0.0);
            float3 q = float3(dot(p, cShNear[0]), dot(p, cShNear[1]), dot(p, cShNear[2]));
            float2 e = abs(q.xy - 0.5);
            float in_ = saturate((0.49 - max(e.x, e.y)) * 14.0);   // the near map's rim runs into the far one
            [branch] if (in_ > 0.0) lit = SunSeen(sSunNear, float3(q.xy, q.z - cShBias.x), cShadeK.x);
            [branch] if (in_ < 1.0) {
                q = float3(dot(p, cShFar[0]), dot(p, cShFar[1]), dot(p, cShFar[2]));
                e = abs(q.xy - 0.5);
                float2 far = max(e.x, e.y) < 0.49 ? SunSeen(sSunFar, float3(q.xy, q.z - cShBias.y), cShadeK.y) : float2(1.0, 0.0);
                lit = lerp(far, lit, in_);
            }
            o.x = 1.0 - lit.x;
            [branch] if (lit.y * cLeaf.y > 0.01) {
                // not on the crowns themselves: the leaves must be well above (17 feet towards the sun)
                q = float3(dot(p, cShFar[0]), dot(p, cShFar[1]), dot(p, cShFar[2]) - 200.0 / 44000.0);
                float under = 1.0 - 0.25 * (tex2Dlod(sSunFar, float4(q, 0)).r + tex2Dlod(sSunFar, float4(q.xy + float2(1.0 / 2048.0, 0), q.z, 0)).r +
                                            tex2Dlod(sSunFar, float4(q.xy + float2(0, 3.0 / 2048.0), q.z, 0)).r + tex2Dlod(sSunFar, float4(q.xy + float2(1.0, 3.0) / 2048.0, q.z, 0)).r);
                lit.y *= saturate(under * 2.4 - 0.1);
                float2 lf = float2(dot(p.xyz, cDapA.xyz) + cDapA.w, dot(p.xyz, cDapB.xyz) + cDapB.w);
                // a tree by itself lets more through than a wood: two sprays of leaves, one finer (whole numbers, or it jumps where the picture repeats)
                float far1 = log2(z * 0.0010), l1 = tex2Dlod(sLeaves, float4(lf * cLeaf.x, 0, max(far1 + 0.4, soft))).r, l2 = tex2Dlod(sLeaves, float4(lf * (cLeaf.x + 3.0) + 0.37, 0, max(far1 + 1.2, soft))).r;
                o.x = lerp(o.x, saturate(1.0 - max(l1, l2) * 1.5) * cLeaf.y, lit.y);
                leafy = lit.y;
            }
            o.x *= saturate((cShadeK.z - z) * 0.0004);
        }
        [branch] if (cDapCol.w > 0.0 && lum < 0.806 && z < cDapAir.w) {
            float2 at = float2(dot(p.xyz, cDapA.xyz) + cDapA.w, dot(p.xyz, cDapB.xyz) + cDapB.w);
            o.y = tex2Dlod(sGaps, float4(at, 0, max(log2(z * 0.0010), soft) * step(cDapAir.z, 0.5) + cDapAir.z)).r * saturate((cDapAir.w - z) * 0.0004) * (1.0 - leafy);
        }
    }
    return o;
}
// The same in the light layer's size, first: most of the picture is plain sun or plain shade, and is taken from there. Only where it changes, at the edges
// of shadows and pockets, every pixel is worked out. For the others a single look: each one more, at full size, is 0.14 ms on a Radeon 610M.
float4 PS_SunFirst(float2 uv : TEXCOORD0) : COLOR { return float4(SunFacts(uv, 0.0, 0.5), 0.0, dot(tex2Dlod(sSunSmall, float4(uv, 0, 0)).rgb, float3(0.3, 0.59, 0.11))); }
// ... where those are (z), and one pixel round them
float4 PS_SunEdge(float2 uv : TEXCOORD0) : COLOR {
    float4 m = tex2Dlod(sSunFirst, float4(uv, 0, 0));
    float2 lo = m.xy, hi = m.xy;
    [unroll] for (int i = 0; i < 9; ++i) {
        float2 q = tex2Dlod(sSunFirst, float4(uv + float2(i % 3 - 1, i / 3 - 1) * cShBias.zw, 0, 0)).rg;
        lo = min(lo, q); hi = max(hi, q);
    }
    return float4(m.xy, max(hi.x - lo.x, hi.y - lo.y) > 0.05 ? 1.0 : 0.0, m.w);
}
// What the game has painted dark is in the shade already, what is bright already stays as it is. (Behind a branch: with clip() alone every sunny pixel
// was worked out to the end and thrown away.)
float4 cSunA : register(c22);   // rgb (what is left in the shade - 1) * how much of it * 0.5
float4 cSunB : register(c23);   // rgb (the sunlight + 0.5) * how much brighter
float4 SunGain(float2 k, float lum) {
    float3 g = 0.5 + cSunA.rgb * (k.x * smoothstep(0.05, 0.32, lum));
    g *= 1.0 + cSunB.rgb * (k.y * (1.0 - saturate(lum * 1.8 - 0.45))) * lerp(float3(0.88, 1.05, 0.70), 1.0, min(k.y * 1.7 + cDapAir.z, 1.0));   // (at their edges it comes through the leaves, green)
    return float4(saturate(g), 1.0);
}
float4 PS_Sunlit(float2 uv : TEXCOORD0) : COLOR {
    float4 k = tex2Dlod(sSunFirst, float4(uv, 0, 0)), o = 0.5;
    float much = k.x + k.y + k.z - 0.012;
    [branch] if (much >= 0.0) {
        [branch] if (k.z > 0.0) k.xy = SunFacts(uv, 0.0, k.w);
        much = k.x + k.y - 0.012;
        o = SunGain(k.xy, k.w);
    }
    clip(much);   // as it is: nothing to write
    return o;
}
// woods, full of pockets of light: edges nearly everywhere, so all of it at once is quicker
float4 PS_SunlitAll(float2 uv : TEXCOORD0) : COLOR {
    float lum = dot(tex2Dlod(sSunSmall, float4(uv, 0, 0)).rgb, float3(0.3, 0.59, 0.11));
    float2 k = SunFacts(uv, 0.0, lum);
    float much = k.x + k.y - 0.012;
    float4 o = 0.5;
    [branch] if (much >= 0.0) o = SunGain(k, lum);
    clip(much);
    return o;
}
// The same light on the riders and their bikes, place by place (user 2026-12-28: "make the rider model react to the shadow by makinga part of its body/bike
// illuminated while the other dimmed when crossing an area where there is shadow"). Only their pixels (stencil). What is turned away from the sun
// has none of it to lose or to win: which way a pixel faces is told by the depth round it, always the nearer neighbour on each side.
float3 RiderAt(float2 uv) { return float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0) * ReZ(uv); }
float4 PS_SunRider(float2 uv : TEXCOORD0) : COLOR {
    float2 k = SunFacts(uv, cLeaf.z, 0.5);
    // in the woods what no pocket of light falls on is under the leaves
    k.y = smoothstep(0.08, 0.62, k.y);   // clear edges: on something this small a soft one is only a dull tone
    float3 p = RiderAt(uv);
    [branch] if (cLeaf.w > 0.0 && p.z < cShadeK.z) {   // (only a little where nothing stands between him and the sun: the ground there is lit as well)
        float4 q = float4(p, 1.0);
        float3 f = float3(dot(q, cShFar[0]), dot(q, cShFar[1]), dot(q, cShFar[2]) - 120.0 / 44000.0);
        float under = 1.0 - 0.25 * (tex2Dlod(sSunFar, float4(f, 0)).r + tex2Dlod(sSunFar, float4(f.xy + float2(5.0, 0) / 2048.0, f.z, 0)).r +
                                    tex2Dlod(sSunFar, float4(f.xy + float2(0, 5.0) / 2048.0, f.z, 0)).r + tex2Dlod(sSunFar, float4(f.xy + float2(5.0, 5.0) / 2048.0, f.z, 0)).r);
        k.x = max(k.x, cLeaf.w * lerp(0.30, 1.0, saturate(under * 2.2)) * (1.0 - k.y) * saturate((cDapAir.w - p.z) * 0.0004));
    }
    float much = k.x + k.y - 0.012;
    float4 o = 0.5;
    [branch] if (much >= 0.0) {
    float3 l = RiderAt(uv - float2(cRider.z, 0)), r = RiderAt(uv + float2(cRider.z, 0)), t = RiderAt(uv - float2(0, cRider.w)), d = RiderAt(uv + float2(0, cRider.w));
    float3 across = abs(l.z - p.z) < abs(r.z - p.z) ? p - l : r - p, down = abs(t.z - p.z) < abs(d.z - p.z) ? p - t : d - p;
    float3 n = normalize(cross(down, across) + float3(0, 0, -1e-6));
    n = dot(n, p) > 0.0 ? -n : n;
    float3 toSun = cShade.w > 0.0 ? -normalize(cShNear[2].xyz) : cReSun.xyz;
    float face = lerp(0.55, 1.0, smoothstep(-0.30, 0.45, dot(n, toSun)));
    float lum = dot(tex2Dlod(sSunSmall, float4(uv, 0, 0)).rgb, float3(0.3, 0.59, 0.11));
    float3 gain = lerp(1.0, cShade.rgb, k.x * min(cShade.w * 1.45, 0.95) * cRider.x * face);
    gain *= 1.0 + k.y * cRider.y * face * (1.0 - saturate(lum * 1.3 - 0.45)) * (cDapCol.rgb + 0.4);
    o = float4(saturate(gain * 0.5), 1.0);
    }
    clip(much);
    return o;
}
// The maps themselves
float4 cSmClip[4] : register(c0);
struct SmOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
SmOut VS_SunMap(float4 pos : POSITION, float2 uv : TEXCOORD0) {
    SmOut o;
    float4 p = float4(pos.xyz, 1.0);
    o.pos = float4(dot(p, cSmClip[0]), dot(p, cSmClip[1]), dot(p, cSmClip[2]), 1.0);
    o.uv = uv;
    return o;
}
float4 PS_SunSolid(float2 uv : TEXCOORD0) : COLOR { return 1.0; }
// Fences, banners, people: cut out, but no leaves. All of what is there stops the light.
float4 PS_SunCutHard(float2 uv : TEXCOORD0) : COLOR { clip(tex2D(sSrc, uv).a - 0.5); return 1.0; }
// Leaves let half of the light through: every other pixel, as on a chess board, which the soft reading makes half a shadow, however many lie over each
// other. (All of it, a wood was as good as black.)
float4 PS_SunCut(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    clip(tex2D(sSrc, uv).a - 0.35);
    clip(0.25 - frac((floor(vpos.x) + floor(vpos.y)) * 0.5));
    return 1.0;
}
// ---- Floodlights (looks.cpp; user 2026-12-27: "For the arenass (indoor night), can we dynamically harmonize the lighting so it actually looks like how
// real life arenas would behave"): the game lights track and stands alike. Here lamps in rows high over the floor lay white pools on it that run into
// each other, and stand as faint cones in the dusty air; the stands, above and behind them, stay darker. What shines itself is left alone.
// Signs and neon tubes shine too (user 2026-12-27: "for arenas that has neon lighting, lets add emmisive glow that blends well with the venue"): full
// colours, bright, off the floor and not right in front of the camera, where the riders are.
float Neon(float3 c, float up, float z) {
    float top = max(c.r, max(c.g, c.b)), low = min(c.r, min(c.g, c.b));
    return smoothstep(0.42, 0.80, top) * smoothstep(0.35, 0.70, (top - low) / max(top, 0.05)) * smoothstep(110.0, 230.0, up) * smoothstep(450.0, 900.0, z);
}
float4 PS_Arena(float2 uv : TEXCOORD0) : COLOR {
    float4 z4 = HazeDepths(uv);
    float z = min(min(z4.x, z4.y), min(z4.z, z4.w));
    float3 ray = float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0), w = ray.x * cArX.xyz + ray.y * cArY.xyz + cArZ.xyz;
    // (the Track Editor's corner pieces leave no depth: a hole there, with the light of some place far below. Nothing is lit under the floor)
    if (w.y < -0.001 && cArAt.x > 0) z = min(z, (cArAt.x + 40.0) / -w.y);
    float2 here = float2(cArX.w, cArZ.w);
    float3 c = tex2Dlod(sSrc, float4(uv + cReSize.zw, 0, 0)).rgb;
    float lum = dot(c, float3(0.3, 0.59, 0.11)), up = cArAt.x + w.y * z, fl = 1.0 - smoothstep(260.0, 800.0, up);
    float pool = LampPool(LampFrom(here + w.xz * z)) * saturate((9000.0 - z) * 0.0003);
    float gain = lerp(0.56, 1.16 + 0.70 * pool, fl), own = smoothstep(0.50, 0.85, lum);
    float neon = Neon(c, up, z);
    gain = lerp(1.0, lerp(lerp(gain, 1.0, own), 1.45, neon), cArLamp.w * step(z, cRe0.w * 0.98));
    return float4(c * cArLamp.rgb * (0.10 * pool * fl * cArLamp.w * (1.0 - own)), min(kMid * gain, 1.0));
}
float4 PS_LampMask(float2 uv : TEXCOORD0) : COLOR {
    float z = ReZ(uv);
    float3 ray = float3((uv.x * 2.0 - 1.0) * cRe0.x, (1.0 - uv.y * 2.0) * cRe0.y, 1.0), c = tex2D(sSrc, uv).rgb;
    float up = cArAt.x + dot(ray, float3(cArX.y, cArY.y, cArZ.y)) * z;
    float neon = Neon(c, up, z);
    float lamp = smoothstep(0.62, 0.90, dot(c, float3(0.3, 0.59, 0.11))) * smoothstep(550.0, 1000.0, up);
    return float4(c * max(lamp, neon * 1.3) * step(z, cRe0.w * 0.98), 1.0);
}
float4 cGlow : register(c21);        // x how strong (Haze sets c21 anew after this)
float4 PS_GlowAdd(float2 uv : TEXCOORD0) : COLOR { return float4(tex2D(sSrc, uv).rgb * lerp(1.0, cArLamp.rgb, 0.6) * (cGlow.x * cArLamp.w), 0); }
// ---- The lamps themselves (lamps.cpp; user 2026-12-27: "apply the same lens flare effect for stage lights at night, with its matching glow"): a glow and a
// star on each, and in the lens the discs and the ring the sun has. Whole or not at all: by the depth round the lamp's own place.
struct LampOut { float4 pos : POSITION; float4 uv : TEXCOORD0; float3 at : TEXCOORD1; float3 rgb : TEXCOORD2; };
LampOut VS_Lamp(float3 pos : POSITION, float4 uv : TEXCOORD0, float3 at : TEXCOORD1, float3 rgb : TEXCOORD2) {
    LampOut o;
    o.pos = float4(pos.xy, 0, 1);
    o.uv = uv;
    o.at = at;
    o.rgb = rgb;
    return o;
}
float4 PS_Lamp(float4 uv : TEXCOORD0, float3 at : TEXCOORD1, float3 rgb : TEXCOORD2) : COLOR {
    float r = length(uv.xy), in_ = saturate(1.0 - r);
    clip(in_ - 0.002);
    float3 seen = 0;
    static const float2 k[5] = {float2(0, 0), float2(0.7, 0.4), float2(-0.7, -0.4), float2(-0.4, 0.8), float2(0.4, -0.8)};
    float vis = 0;
    [unroll] for (int i = 0; i < 5; ++i) vis += step(at.z, ReZ(at.xy + k[i] * float2(0.0035, 0.006)));
    vis *= 0.2;
    if (uv.z < 0.5) {
        float2 a = abs(uv.xy);
        float star = exp(-a.y * 34.0) * exp(-a.x * 3.4) + 0.45 * exp(-a.x * 42.0) * exp(-a.y * 5.0);
        seen = 0.42 * in_ * in_ * in_ + 1.1 * exp(-r * r * 90.0) + star * 0.6 * saturate(in_ * 4.0);
    } else if (uv.z < 1.5) seen = saturate((0.92 - r * float3(0.95, 1.0, 1.07)) * 9.0) * (0.5 + 0.5 * r * r);
    else { float3 e = r - float3(0.89, 0.83, 0.77); seen = exp(-e * e * 330.0); }
    return float4(seen * rgb * vis, 0);
}
// ---- First person's glass (lens.cpp; user 2026-12-27): a little colour fringe towards the corners, and specks of mud on the goggles, out of
// focus, that the wind takes away.
float4 cLens : register(c0);        // x the fringe at the corners (uv), y aspect (w/h)
float4 cSpeck : register(c1);       // xy where (uv), z radius (picture heights), w how much it covers
float4 PS_Lens(float2 uv : TEXCOORD0) : COLOR {
    float2 d = uv - 0.5, o = d * dot(d, d) * cLens.x;
    float3 c = float3(tex2Dlod(sSrc, float4(uv + o, 0, 0)).r, tex2Dlod(sSrc, float4(uv, 0, 0)).g, tex2Dlod(sSrc, float4(uv - o, 0, 0)).b);
    return float4(c, 1.0);
}
// one speck, drawn only where it is (all six for every pixel of the picture cost first person 10 fps): multiplied onto the picture
float4 PS_Speck(float2 uv : TEXCOORD0) : COLOR {
    float4 s = cSpeck;
    float2 q = (uv - s.xy) * float2(cLens.y, 1.0) / max(s.z, 0.001);
    float qq = dot(q, q), r = qq * (1.0 + 0.35 * sin(q.x * 3.1 + s.z * 900.0) * sin(q.y * 2.7 + s.z * 500.0) + 0.5 * q.x * q.y / (qq + 0.01));   // never below 0: that covered half the picture
    return float4(lerp(1.0, float3(0.36, 0.29, 0.22), smoothstep(1.0, 0.1, r) * s.w), 1.0);
}

// ---- Rain on the camera (rain_lens.cpp): one drop. q: xy its own place (x along the way it runs), z cover, w a random number; c: its middle (uv), that way.
struct RainOut { float4 pos : POSITION; float4 q : TEXCOORD0; float4 c : TEXCOORD1; float run : TEXCOORD2; };
RainOut VS_Rain(float3 pos : POSITION, float4 q : TEXCOORD0, float4 c : TEXCOORD1) {
    RainOut o;
    o.pos = float4(pos.xy, 0.0, 1.0);
    o.q = q; o.c = c; o.run = pos.z;
    return o;
}
float4 PS_Rain(float4 q : TEXCOORD0, float4 c : TEXCOORD1, float run : TEXCOORD2) : COLOR {
    // round when it hangs, a tear when it runs; never quite even
    float2 p = float2(q.x, q.y / lerp(1.0, 0.42 + 0.58 * saturate(q.x * 0.5 + 0.5), run));
    float rr = dot(p, p) * (1.0 + 0.16 * sin(p.x * 2.6 + q.w * 7.0) * sin(p.y * 2.2 + q.w * 3.0));
    float soft = max(fwidth(rr) * 1.4, 0.16), a = saturate((1.0 - rr) / soft) * q.z;
    clip(a - 0.004);
    float2 n = c.zw * q.x + float2(-c.w, c.z) * p.y;                          // its slope, on the screen
    float bulge = 0.35 + 0.65 * saturate(rr);
    float2 uv = c.xy - n * bulge * float2(0.30 / cLens.x, 0.30);              // upside down and wide
    float3 seen = tex2Dlod(sSrc, float4(clamp(uv, 0.004, 0.996), 0, 0)).rgb, round_ = tex2Dlod(sSrc, float4(c.xy, 0, 0)).rgb;
    float rim = smoothstep(0.45, 1.0, rr);
    seen *= 1.06 - 0.46 * rim * (0.65 - 0.35 * n.y);                          // darker to the rim, most at the top
    float2 h = n - float2(-0.34, -0.42);
    seen += (0.10 + 0.45 * dot(round_, 0.333)) * exp(-dot(h, h) * 22.0);      // the sky's light on it
    return float4(seen, a * 0.94);
}
