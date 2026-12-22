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
float4 cFrame : register(c8);   // x white frame width (picture heights), 0 none; y top shade 0..1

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
    c *= cGrade.x;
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
float4 cRideTaps : register(c24);   // x the most taps along a streak; zw one full-size pixel (uv), for PS_RideMip0
// this pixel's streak (uv), its length in pixels of this target, and how much it covers the sharp picture; k: rider
bool RideStreak(float2 uv, out float2 m, out float px, out float a, out float k, out float soft) {
    float3 p = PanViewPos(uv);
    k = PanRider(p);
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
float4 PS_RideVel(float2 uv : TEXCOORD0) : COLOR {
    float2 m; float px, a, k, soft;
    RideStreak(uv, m, px, a, k, soft);
    return float4(m, 0, 1);
}
// the soft copy's first level (half size): the 4 pixels it covers, riders' pixels left out (premultiplied by the mask).
// sSrc the picture, s1 the mask (alpha 0 on riders), only made inside cRideRect (uv x0 y0 x1 y1: around the riders);
// cRideTaps.zw one full-size pixel (uv). Point sampled.
sampler2D sRideMask : register(s1);
float4 cRideRect : register(c25);
float4 PS_RideMip0(float2 uv : TEXCOORD0) : COLOR {
    float2 h = cRideTaps.zw * 0.5;
    const float2 o[4] = {float2(-h.x, -h.y), float2(h.x, -h.y), float2(-h.x, h.y), float2(h.x, h.y)};
    float4 s = 0;
    [branch] if (all(uv > cRideRect.xy) && all(uv < cRideRect.zw)) {
        [unroll] for (int i = 0; i < 4; ++i) {
            float w = tex2Dlod(sRideMask, float4(uv + o[i], 0, 0)).a;
            s += float4(tex2Dlod(sSrc, float4(uv + o[i], 0, 0)).rgb * w, w);
        }
    } else {
        [unroll] for (int i = 0; i < 4; ++i) s += float4(tex2Dlod(sSrc, float4(uv + o[i], 0, 0)).rgb, 1.0);
    }
    return s * 0.25;
}// ---- Speed Blur: the world is drawn into a texture of ours (sSrc) and PS_RideComposite writes it to the game's target
// with the streaks, in one full-size pass.
// Smooth Edges (Advanced Display; user 2026-12-21: "smoothen the edges for a bit for 3d models ... sharp edges that
// lights up each pixel"): FXAA (the classic PC version: 4 diagonal half-pixel taps, a 2-4 tap blend along the edge,
// flat areas skip out early) on the world picture before the HUD, so text and menus stay crisp. sSrc must be sampled
// linearly. cFxaa: xy one pixel (uv), z 1 = on.
float4 cFxaa : register(c23);
float4 cRideBright : register(c26);   // x the game brightness (factor) for the redirected picture, 1 = none
float FxLuma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 Fxaa(float2 uv) {
    float2 px = cFxaa.xy;
    float3 rgbM = tex2Dlod(sSrc, float4(uv, 0, 0)).rgb;
    float nw = FxLuma(tex2Dlod(sSrc, float4(uv + float2(-0.5, -0.5) * px, 0, 0)).rgb);
    float ne = FxLuma(tex2Dlod(sSrc, float4(uv + float2(0.5, -0.5) * px, 0, 0)).rgb);
    float sw = FxLuma(tex2Dlod(sSrc, float4(uv + float2(-0.5, 0.5) * px, 0, 0)).rgb);
    float se = FxLuma(tex2Dlod(sSrc, float4(uv + float2(0.5, 0.5) * px, 0, 0)).rgb);
    float m = FxLuma(rgbM);
    float lo = min(m, min(min(nw, ne), min(sw, se))), hi = max(m, max(max(nw, ne), max(sw, se)));
    [branch] if (hi - lo < max(0.0625, hi * 0.166)) return rgbM;   // no edge here
    float2 dir = float2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) * (0.25 * 0.125), 1.0 / 128.0);
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), -8.0, 8.0) * px;
    float3 a = 0.5 * (tex2Dlod(sSrc, float4(uv + dir * (1.0 / 3.0 - 0.5), 0, 0)).rgb +
                      tex2Dlod(sSrc, float4(uv + dir * (2.0 / 3.0 - 0.5), 0, 0)).rgb);
    float3 b = a * 0.5 + 0.25 * (tex2Dlod(sSrc, float4(uv - dir * 0.5, 0, 0)).rgb +
                                 tex2Dlod(sSrc, float4(uv + dir * 0.5, 0, 0)).rgb);
    float lb = FxLuma(b);
    return lb < lo || lb > hi ? a : b;
}
float4 PS_Fxaa(float2 uv : TEXCOORD0) : COLOR {
    return float4(saturate(Fxaa(uv) * cRideBright.x), tex2Dlod(sSrc, float4(uv, 0, 0)).a);
}
// the redirected picture unchanged but for the brightness (riders' pixels, a frame without streaks)
float4 PS_RideKeep(float2 uv : TEXCOORD0) : COLOR {
    float4 c = tex2Dlod(sSrc, float4(uv, 0, 0));
    return float4(saturate(c.rgb * cRideBright.x), c.a);
}

sampler2D sRideVel : register(s1);   // PS_RideVel's streaks (uv), filtered
sampler2D sRideMip : register(s2);   // the soft copy, premultiplied by the riders' mask, trilinear
float4 PS_RideComposite(float2 uv : TEXCOORD0) : COLOR {
    float4 c = tex2Dlod(sSrc, float4(uv, 0, 0));
    float2 m = tex2Dlod(sRideVel, float4(uv, 0, 0)).xy;
    float px = length(m / cFxaa.xy);           // streak length in pixels
    float a = saturate((px - 0.5) / 1.5);      // how much the streak replaces the sharp pixel
    // Smooth Edges only where the streaks don't cover the picture anyway (most of the frame at speed): saves its taps
    [branch] if (cFxaa.z > 0.5 && a < 0.9) c.rgb = Fxaa(uv);
    if (cFxaa.w > 0.5) return float4(a, a, a, 1.0);   // background test: the streaks' cover
    [branch] if (a > 0.0) {
        float cnt = clamp(ceil(px * 0.5), 2.0, cRideTaps.x);
        float gap = px / cnt;
        float3 sum = 0;
        float w = 0;
        [branch] if (gap <= 2.0) {
            [loop] for (float i = 0; i < cnt; ++i)
                sum += tex2Dlod(sSrc, float4(uv + m * ((i + 0.5) / cnt - 0.5), 0, 0)).rgb;
            w = cnt;
        } else {
            float lod = log2(gap) - 1.0;   // level 0 is half size: one texel covers 2 pixels
            [loop] for (float i = 0; i < cnt; ++i) {
                float4 t = tex2Dlod(sRideMip, float4(uv + m * ((i + 0.5) / cnt - 0.5), 0, lod));
                sum += t.rgb;
                w += t.a;
            }
        }
        if (w > 0.02) c.rgb = lerp(c.rgb, sum / w, a);
    }
    return float4(saturate(c.rgb * cRideBright.x), c.a);
}// ---- radial speed blur: streaks pointing away from the focus point, none inside its sharp area -----------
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