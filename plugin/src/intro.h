#pragma once

// [Display] SkipIntro: skip the logo / intro movies at startup (intro.cpp).
void InstallIntroHook();
// The game has reached its menus once (startup movies are over).
bool IntroStartupOver();
