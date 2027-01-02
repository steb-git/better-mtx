# Compiles plugin\src\shaders\photo.hlsl into plugin\src\shaders\photo_shaders.h (byte arrays), with fxc from the
# Windows SDK. Run after changing the .hlsl; the generated header is committed, so building the plugin needs no fxc.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$src = Join-Path $root 'plugin\src\shaders\photo.hlsl'
$out = Join-Path $root 'plugin\src\shaders\photo_shaders.h'
$fxc = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter fxc.exe |
    Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
if (-not $fxc) { throw 'fxc.exe not found (Windows SDK)' }
$entries = @(
    @{ e = 'VS_Quad';  p = 'vs_3_0'; v = 'kVsQuad' },
    @{ e = 'PS_Down';  p = 'ps_3_0'; v = 'kPsDown' },
    @{ e = 'PS_Blur';  p = 'ps_3_0'; v = 'kPsBlur' },
    @{ e = 'PS_Final'; p = 'ps_3_0'; v = 'kPsFinal' },
    @{ e = 'PS_Accum'; p = 'ps_3_0'; v = 'kPsAccum' },
    @{ e = 'PS_Radial'; p = 'ps_3_0'; v = 'kPsRadial' },
    @{ e = 'PS_Pan'; p = 'ps_3_0'; v = 'kPsPan' },
    @{ e = 'PS_Logo'; p = 'ps_3_0'; v = 'kPsLogo' },
    @{ e = 'PS_RideVel'; p = 'ps_3_0'; v = 'kPsRideVel' },
    @{ e = 'PS_RideComposite'; p = 'ps_3_0'; v = 'kPsRideComposite' },
    @{ e = 'PS_RideMip0'; p = 'ps_3_0'; v = 'kPsRideMip0' },
    @{ e = 'PS_PanVel'; p = 'ps_3_0'; v = 'kPsPanVel' },
    @{ e = 'PS_RideKeep'; p = 'ps_3_0'; v = 'kPsRideKeep' },
    @{ e = 'PS_SoftShadow'; p = 'ps_2_0'; v = 'kPsSoftShadow' },
    @{ e = 'PS_SoftShadowLite'; p = 'ps_2_0'; v = 'kPsSoftShadowLite' },
    @{ e = 'PS_Fxaa'; p = 'ps_3_0'; v = 'kPsFxaa' },
    @{ e = 'PS_Sharpen'; p = 'ps_2_0'; v = 'kPsSharpen' },
    @{ e = 'PS_Vignette'; p = 'ps_3_0'; v = 'kPsVignette' },
    @{ e = 'PS_Gloss'; p = 'ps_2_b'; v = 'kPsGloss' },
    @{ e = 'PS_Relight'; p = 'ps_3_0'; v = 'kPsRelight' },
    @{ e = 'PS_RayMask'; p = 'ps_3_0'; v = 'kPsRayMask' },
    @{ e = 'PS_RayBlur'; p = 'ps_3_0'; v = 'kPsRayBlur' },
    @{ e = 'PS_RayAdd'; p = 'ps_3_0'; v = 'kPsRayAdd' },
    @{ e = 'PS_SunProbe'; p = 'ps_3_0'; v = 'kPsSunProbe' },
    @{ e = 'VS_Water'; p = 'vs_3_0'; v = 'kVsWater' },
    @{ e = 'PS_Water'; p = 'ps_3_0'; v = 'kPsWater' },
    @{ e = 'PS_WaterMirror'; p = 'ps_3_0'; v = 'kPsWaterMirror' },
    @{ e = 'VS_Track'; p = 'vs_3_0'; v = 'kVsTrack' },
    @{ e = 'PS_Track'; p = 'ps_3_0'; v = 'kPsTrack' },
    @{ e = 'PS_Wake'; p = 'ps_3_0'; v = 'kPsWake' },
    @{ e = 'VS_Rut'; p = 'vs_3_0'; v = 'kVsRut' }, @{ e = 'VS_RutZ'; p = 'vs_3_0'; v = 'kVsRutZ' }, @{ e = 'PS_RutNone'; p = 'ps_3_0'; v = 'kPsRutNone' }, @{ e = 'PS_Rut'; p = 'ps_3_0'; v = 'kPsRut' }, @{ e = 'VS_Litter'; p = 'vs_3_0'; v = 'kVsLitter' }, @{ e = 'PS_Litter'; p = 'ps_3_0'; v = 'kPsLitter' },
    @{ e = 'PS_Haze'; p = 'ps_3_0'; v = 'kPsHaze' },
    @{ e = 'PS_AirFog'; p = 'ps_3_0'; v = 'kPsAirFog' }, @{ e = 'PS_AirBeams'; p = 'ps_3_0'; v = 'kPsAirBeams' }, @{ e = 'PS_AirBoth'; p = 'ps_3_0'; v = 'kPsAirBoth' }, @{ e = 'PS_HazeAir'; p = 'ps_3_0'; v = 'kPsHazeAir' }, @{ e = 'PS_AirSoft'; p = 'ps_3_0'; v = 'kPsAirSoft' }, @{ e = 'PS_VelSoft'; p = 'ps_3_0'; v = 'kPsVelSoft' }, @{ e = 'PS_DustCover'; p = 'ps_3_0'; v = 'kPsDustCover' }, @{ e = 'PS_VelMarks'; p = 'ps_3_0'; v = 'kPsVelMarks' }, @{ e = 'PS_LitStreak'; p = 'ps_3_0'; v = 'kPsLitStreak' }, @{ e = 'PS_DepthProbe'; p = 'ps_3_0'; v = 'kPsDepthProbe' },
    @{ e = 'PS_Arena'; p = 'ps_3_0'; v = 'kPsArena' }, @{ e = 'PS_LampMask'; p = 'ps_3_0'; v = 'kPsLampMask' }, @{ e = 'PS_GlowAdd'; p = 'ps_3_0'; v = 'kPsGlowAdd' },
    @{ e = 'PS_Lens'; p = 'ps_3_0'; v = 'kPsLens' },
    @{ e = 'PS_Speck'; p = 'ps_3_0'; v = 'kPsSpeck' }, @{ e = 'VS_Rain'; p = 'vs_3_0'; v = 'kVsRain' }, @{ e = 'PS_Rain'; p = 'ps_3_0'; v = 'kPsRain' },
    @{ e = 'PS_Ao'; p = 'ps_3_0'; v = 'kPsAo' },
    @{ e = 'PS_AoDepth'; p = 'ps_3_0'; v = 'kPsAoDepth' },
    @{ e = 'PS_AoBlur'; p = 'ps_3_0'; v = 'kPsAoBlur' },
    @{ e = 'PS_Surf1'; p = 'ps_2_a'; v = 'kPsSurf1' },
    @{ e = 'PS_Surf2'; p = 'ps_2_a'; v = 'kPsSurf2' },
    @{ e = 'PS_Surf3'; p = 'ps_2_a'; v = 'kPsSurf3' },
    @{ e = 'PS_Surf4'; p = 'ps_2_a'; v = 'kPsSurf4' },
    @{ e = 'PS_Surf1C'; p = 'ps_2_a'; v = 'kPsSurf1C' },
    @{ e = 'PS_Surf2C'; p = 'ps_2_a'; v = 'kPsSurf2C' },
    @{ e = 'PS_Surf3C'; p = 'ps_2_a'; v = 'kPsSurf3C' },
    @{ e = 'PS_Surf4C'; p = 'ps_2_a'; v = 'kPsSurf4C' },
    @{ e = 'PS_Surf1L'; p = 'ps_2_a'; v = 'kPsSurf1L' },
    @{ e = 'PS_Surf2L'; p = 'ps_2_a'; v = 'kPsSurf2L' },
    @{ e = 'PS_Surf3L'; p = 'ps_2_a'; v = 'kPsSurf3L' },
    @{ e = 'PS_Surf4L'; p = 'ps_2_a'; v = 'kPsSurf4L' },
    @{ e = 'PS_SurfR1'; p = 'ps_2_a'; v = 'kPsSurfR1' },
    @{ e = 'PS_SurfR2'; p = 'ps_2_a'; v = 'kPsSurfR2' },
    @{ e = 'PS_SurfB1'; p = 'ps_2_a'; v = 'kPsSurfB1' },
    @{ e = 'PS_SurfB2'; p = 'ps_2_a'; v = 'kPsSurfB2' },
    @{ e = 'PS_RelightAo'; p = 'ps_3_0'; v = 'kPsRelightAo' },
    @{ e = 'PS_Dapple'; p = 'ps_3_0'; v = 'kPsDapple' },
    @{ e = 'PS_Sunlit'; p = 'ps_3_0'; v = 'kPsSunlit' },
    @{ e = 'PS_SunlitAll'; p = 'ps_3_0'; v = 'kPsSunlitAll' }, @{ e = 'PS_SunRider'; p = 'ps_3_0'; v = 'kPsSunRider' }, @{ e = 'PS_SunCutHard'; p = 'ps_3_0'; v = 'kPsSunCutHard' },
    @{ e = 'PS_SunFirst'; p = 'ps_3_0'; v = 'kPsSunFirst' },
    @{ e = 'PS_SunEdge'; p = 'ps_3_0'; v = 'kPsSunEdge' },
    @{ e = 'VS_SunMap'; p = 'vs_3_0'; v = 'kVsSunMap' },
    @{ e = 'VS_Lamp'; p = 'vs_3_0'; v = 'kVsLamp' },
    @{ e = 'PS_Lamp'; p = 'ps_3_0'; v = 'kPsLamp' },
    @{ e = 'PS_SunSolid'; p = 'ps_3_0'; v = 'kPsSunSolid' },
    @{ e = 'PS_SunCut'; p = 'ps_3_0'; v = 'kPsSunCut' },
    @{ e = 'PS_ConsoleFog'; p = 'ps_3_0'; v = 'kPsConsoleFog' },
    @{ e = 'PS_GsSprite'; p = 'ps_2_0'; v = 'kPsGsSprite' }
)
$tmp = Join-Path $env:TEMP ('bmtx_shaders_' + [guid]::NewGuid())
New-Item -ItemType Directory $tmp | Out-Null
try {
    $text = "// Generated by tools\build_shaders.ps1 from photo.hlsl. Do not edit.`n#pragma once`n"
    $failed = $entries | ForEach-Object -ThrottleLimit 4 -Parallel {   # four at a time
        $bin = Join-Path $using:tmp ($_.e + '.cso')
        $said = & ($using:fxc).FullName /nologo /O3 /T $_.p /E $_.e /Fo $bin $using:src 2>&1
        if ($LASTEXITCODE -ne 0) { "$($_.e): $(($said | Select-String 'error' | Select-Object -First 2) -join ' ')" }
    }
    if ($failed) { throw "fxc failed on $($failed -join '; ')" }
    foreach ($x in $entries) {
        $bin = Join-Path $tmp ($x.e + '.cso')
        $bytes = [IO.File]::ReadAllBytes($bin)
        $words = for ($i = 0; $i -lt $bytes.Length; $i += 4) { '0x{0:X8}' -f [BitConverter]::ToUInt32($bytes, $i) }
        $lines = for ($i = 0; $i -lt $words.Count; $i += 8) { '    ' + (($words[$i..([Math]::Min($i + 7, $words.Count - 1))]) -join ', ') + ',' }
        $text += "const unsigned long $($x.v)[] = {`n" + ($lines -join "`n") + "`n};`n"
    }
    [IO.File]::WriteAllText($out, $text)
    Write-Output "written $out"
} finally { Remove-Item -Recurse -Force $tmp }
