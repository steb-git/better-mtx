"""In-game settings pages for Better MTX: Options > Better MTX (scripts\\MotoX\\MotoxMenusMain.qb).

Adds
  * a 'Better MTX' item to motox_create_options_menu, right after 'Sound Options';
  * the pages (main page + Display, Controls, Vibration, Xbox, DualShock 4, DualSense) as QB data at the end of
    the file: item arrays like motox_sound_options_menu_info, value lists, a help bar, and one create script per
    page cloned from motox_create_sound_options_menu.
Every option uses the game's motox_array_option_update with the plugin's MTXE_GetOption / MTXE_SetOption
(generic_params { mtxe_opt = <name> }, value = list index); see plugin\\src\\settings_menu.cpp, whose option names
and list lengths must match OPTION_LISTS below. Brightness items reuse MTXE_Get/SetBrightness.

  menu_settings.py <in qb.pre> <out qb.pre>      patch an archive (after menu_sliders.py)
  menu_settings.py --header <out.h>               write the C++ byte arrays used by setup.cpp
"""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(__file__))
import thpre  # noqa: E402

ENTRY = 'scripts\\MotoX\\MotoxMenusMain.qb'
NAMES_USED = set()


def C(n): return zlib.crc32(n.lower().encode()) ^ 0xFFFFFFFF


def N(n):
    NAMES_USED.add(n)
    return b'\x16' + struct.pack('<I', C(n))


def I(v): return b'\x17' + struct.pack('<i', v)
def S(s): s = s.encode() + b'\0'; return b'\x1b' + struct.pack('<I', len(s)) + s


EQ, EOL, LB, RB, LA, RA = b'\x07', b'\x01', b'\x03', b'\x04', b'\x05', b'\x06'
SCRIPT, ENDSCRIPT, IF, ELSE, ENDIF, NOT, LOCAL = b'\x23', b'\x24', b'\x25', b'\x26', b'\x28', b'\x39', b'\x2d'


def kv(k, v): return N(k) + EQ + v


def struct_(*pairs): return LB + b''.join(p + b' ' if False else p for p in pairs) + RB


# ---- value lists ---------------------------------------------------------------------------------
def texts(*labels): return [l for l in labels]


OPTION_LISTS = {
    'mtxe_arr_off_on': ['Off', 'On'],
    'mtxe_arr_fps': ['24', '30', '60'],
    'mtxe_arr_fps_limit': ['60', '75', '90', '120', '144', '165', '240', '360', 'Display', 'Unlimited'],
    'mtxe_arr_vsync': ['Auto', 'On', 'Off'],
    'mtxe_arr_units': ['Imperial', 'Metric'],
    'mtxe_arr_lighting': ['Classic', 'Better'],
    'mtxe_arr_blur': ['Off'] + [str(v) for v in range(1, 11)],               # 11 (10 = 1.5's look)
    'mtxe_arr_trig_start': [str(v) for v in range(0, 46, 5)],                # 10, percent of the pull
    'mtxe_arr_trig_full': [str(v) for v in range(50, 101, 5)],               # 11
    'mtxe_arr_trig_now': [str(v) for v in range(0, 101, 5)],                 # 21
    'mtxe_arr_vignette': ['Off', 'Sides', 'Top', 'Both'],
    'mtxe_arr_super': ['Off', '2x', '3x', '4x'],
    'mtxe_arr_window': ['Windowed', 'Borderless', 'Fullscreen'],
    'mtxe_arr_winsize': ['Fit Screen', '720p', '900p', '1080p', '1440p', '2160p', 'Custom'],
    'mtxe_arr_render': ['Window', 'Full'],
    'mtxe_arr_icons': ['Auto', 'PlayStation', 'Xbox', 'Keyboard'],
    'mtxe_arr_layout': ['Triggers', 'Classic', 'PS2'],
    'mtxe_arr_pct': ['Off'] + [str(v) for v in range(10, 151, 10)],          # 16
    'mtxe_arr_pct100': ['Off'] + [str(v) for v in range(10, 101, 10)],       # 11
    'mtxe_arr_deadzone': [str(v) for v in range(0, 31, 2)],                  # 16
    'mtxe_arr_trigger': [str(v) for v in range(5, 51, 5)],                   # 10
    'mtxe_arr_color': ['Yellow', 'Orange', 'Red', 'Pink', 'Purple', 'Blue', 'Cyan', 'Green', 'White', 'Custom'],
    'mtxe_arr_steering': ['Stick', 'Gyro', 'Mouse'],
    'mtxe_arr_gyro_sens': [str(v) for v in range(1, 11)],                    # 10 (1 = 60 deg full lock .. 10 = 15)
    'mtxe_arr_fov': ['-10', '-5', 'Original'] + ['+%d' % v for v in range(5, 31, 5)],   # 9 (degrees added)
}


def list_def(name, labels):
    o = N(name) + EQ + LA + EOL
    for l in labels:
        o += LB + kv('option_display_text', S(l)) + RB + EOL
    return o + RA + EOL


# ---- items -----------------------------------------------------------------------------------------
OPT_NAMES = set()


def option_item(idx, text, opt, arr):
    OPT_NAMES.add(opt)
    o = LB + EOL
    o += kv('item_index', I(idx)) + EOL
    o += kv('item_text', S(text)) + EOL
    o += kv('item_icon', S('IconGameOptions')) + EOL
    o += kv('pad_choose_script', N('motox_menu_item_skip_to_last')) + EOL
    o += kv('init_script', N('motox_array_option_update')) + EOL
    o += kv('pad_left_script', N('motox_array_option_update')) + EOL
    o += kv('pad_right_script', N('motox_array_option_update')) + EOL
    o += N('has_hmenu') + EOL
    o += kv('option_array', N(arr)) + EOL
    if (len(OPTION_LISTS[arr]) > 4 and arr != 'mtxe_arr_color') or arr == 'mtxe_arr_super':   # (not from Off straight to 4x)
        o += N('option_no_wrap') + EOL
    o += kv('option_read_script', N('MTXE_GetOption')) + EOL
    o += kv('option_write_script', N('MTXE_SetOption')) + EOL
    o += kv('generic_params', LB + kv('mtxe_opt', N(opt)) + RB) + EOL
    return o + RB + EOL


def reading_item(idx, text, opt, arr):
    """An option row that only shows a value (the plugin keeps it up to date): no left / right."""
    o = option_item(idx, text, opt, arr)
    for k in ('pad_left_script', 'pad_right_script'):
        a = kv(k, N('motox_array_option_update'))
        assert o.count(a) == 1
        o = o.replace(a, kv(k, N('nullscript')))
    return o


def brightness_item(idx, text, which):
    o = LB + EOL
    o += kv('item_index', I(idx)) + EOL
    o += kv('item_text', S(text)) + EOL
    o += kv('item_icon', S('IconGameOptions')) + EOL
    o += kv('pad_choose_script', N('motox_menu_item_skip_to_last')) + EOL
    o += kv('init_script', N('motox_array_option_update')) + EOL
    o += kv('pad_left_script', N('motox_array_option_update')) + EOL
    o += kv('pad_right_script', N('motox_array_option_update')) + EOL
    o += kv('generic_params', LB + kv('brightness_target', N(which)) + RB) + EOL
    o += kv('option_read_script', N('MTXE_GetBrightness')) + EOL
    o += kv('option_write_script', N('MTXE_SetBrightness')) + EOL
    o += kv('option_min_value', I(50)) + EOL
    o += kv('option_max_value', I(150)) + EOL
    o += kv('option_change_amount', I(5)) + EOL
    o += N('option_no_wrap') + EOL
    o += N('has_hmenu') + EOL
    return o + RB + EOL


def link_item(idx, text, script, parent='mtxe_create_menu'):
    o = LB + EOL
    o += kv('item_index', I(idx)) + EOL
    o += kv('item_text', S(text)) + EOL
    o += kv('item_icon', S('IconGameOptions')) + EOL
    o += kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N(parent)) + EOL
            + kv('next_menu_script', N(script)) + EOL + RB) + EOL
    return o + RB + EOL


def done_item():
    o = LB + EOL
    o += kv('item_index', I(99)) + EOL
    o += kv('item_text', S('Done')) + EOL
    o += kv('item_icon', S('IconDone')) + EOL
    o += kv('pad_choose_params', LB + kv('next_menu_script', N('motox_create_previous_menu')) + RB) + EOL
    return o + RB + EOL


def items_def(name, items):
    return N(name) + EQ + LA + EOL + b''.join(items) + done_item() + RA + EOL


# (page id, title, restart note, items). Every setting applies when its page is left: no restart notes.
# At most 7 items: with Done that is 8 rows; a 9th pushes the first one up under the title bar.
PAGES = [
    ('display', 'Display', False, [
        option_item(1, 'Button Icons', 'button_icons', 'mtxe_arr_icons'),
        option_item(2, 'Stretch UI', 'stretch_ui', 'mtxe_arr_off_on'),
        brightness_item(3, 'Game Brightness', 'game'),
        brightness_item(4, 'UI Brightness', 'ui'),
        option_item(5, 'Units', 'units', 'mtxe_arr_units'),
        option_item(6, 'Discord Status', 'discord', 'mtxe_arr_off_on'),
        link_item(7, 'Advanced', 'mtxe_create_menu_advanced', 'mtxe_create_menu_display'),   # 'Advanced Display' is cut off at the 4:3 edge here
    ]),
    # user 2026-12-21: a sub-page of Display (its last item) with the window settings and the graphics extras,
    # simply on / off; the Speed Blur 0-10 since 1.6 (user 2026-12-26: "adjustable motion blur")
    ('advanced', 'Advanced Display', False, [
        option_item(1, 'Window Mode', 'window_mode', 'mtxe_arr_window'),
        option_item(2, 'Window Size', 'window_size', 'mtxe_arr_winsize'),
        option_item(3, 'Render Size', 'render_size', 'mtxe_arr_render'),   # user 2026-12-27: dips; at the next start
        option_item(4, 'Skip Intro', 'skip_intro', 'mtxe_arr_off_on'),
        link_item(5, 'Lighting', 'mtxe_create_menu_lighting', 'mtxe_create_menu_advanced'),
        link_item(6, 'Effects', 'mtxe_create_menu_effects', 'mtxe_create_menu_advanced'),
        link_item(7, 'Alerts', 'mtxe_create_menu_alerts', 'mtxe_create_menu_advanced'),
    ]),
    # user 2026-12-26: "lets add alerts as one of the features": the two warning boxes (unplug.cpp, mapper.cpp)
    ('alerts', 'Alerts', False, [
        option_item(1, 'Controller Lost', 'alert_lost', 'mtxe_arr_off_on'),
        option_item(2, 'Controller Apps', 'alert_apps', 'mtxe_arr_off_on'),
    ]),
    # user 2026-12-27: "an option whether the player wants to play the classic lighting (the one that came with the vanilla game) and
    # better (which is what we have now)". Surface Detail (surface.cpp) and Sun Rays belong to Better.
    ('lighting', 'Lighting', False, [
        option_item(1, 'Lighting', 'real_lighting', 'mtxe_arr_lighting'),
        option_item(2, 'Surface Detail', 'surface_detail', 'mtxe_arr_off_on'),
        option_item(3, 'Sun Rays', 'sun_rays', 'mtxe_arr_off_on'),
        option_item(4, 'Ground Fog', 'ground_fog', 'mtxe_arr_off_on'),   # user 2026-12-27: "volumetric fog" (fog.cpp)
        option_item(5, 'Contrast', 'contrast', 'mtxe_arr_blur'),         # user 2026-12-29; Classic and Better (brightness.cpp)
        option_item(6, 'Supersampling', 'supersampling', 'mtxe_arr_super'),   # Tsune-Reient's, pull request #2 (display.cpp, sharpen.cpp);
        option_item(7, 'Sharpening', 'sharpening', 'mtxe_arr_pct100'),        # rows 6 and 7: mtxe_refresh_picture
    ]),
    # the graphics extras, a page of their own since 1.6 (they didn't fit under Advanced)
    ('effects', 'Effects', False, [
        option_item(1, 'Extra Dirt', 'extra_dirt', 'mtxe_arr_off_on'),
        option_item(2, 'Speed Blur', 'speed_blur', 'mtxe_arr_blur'),
        option_item(3, 'Soft Shadows', 'soft_shadows', 'mtxe_arr_off_on'),
        option_item(4, 'Smooth Edges', 'smooth_edges', 'mtxe_arr_off_on'),
        option_item(5, 'Vignette', 'vignette', 'mtxe_arr_vignette'),
        option_item(6, 'Frame Rate', 'frame_rate', 'mtxe_arr_fps'),   # user 2026-12-29: 24 / 30 / 60, 'making it look cinematic' (perf.cpp)
    ]),
    ('controls', 'Controls', False, [
        option_item(1, 'Layout', 'layout', 'mtxe_arr_layout'),
        option_item(2, 'Split Players', 'split_players', 'mtxe_arr_off_on'),
        option_item(3, 'Stick Deadzone', 'stick_deadzone', 'mtxe_arr_deadzone'),
        option_item(4, 'Analog Triggers', 'analog_triggers', 'mtxe_arr_off_on'),
        link_item(5, 'Trigger Calibration', 'mtxe_create_menu_triggers', 'mtxe_create_menu_controls'),
        option_item(6, 'Steering', 'steering', 'mtxe_arr_steering'),
        option_item(7, 'Sensitivity', 'steer_sensitivity', 'mtxe_arr_gyro_sens'),
    ]),
    # user 2026-12-26: "lt r2 brake calibration (all controllers)". Start / Full: the part of the pull that counts; Now:
    # what the game gets from the trigger with the values on this page (settings_menu.cpp, title and rows 3 / 6)
    ('triggers', 'Trigger Calibration', False, [
        option_item(1, 'Gas Start', 'gas_start', 'mtxe_arr_trig_start'),
        option_item(2, 'Gas Full', 'gas_full', 'mtxe_arr_trig_full'),
        reading_item(3, 'Gas Now', 'gas_now', 'mtxe_arr_trig_now'),
        option_item(4, 'Brake Start', 'brake_start', 'mtxe_arr_trig_start'),
        option_item(5, 'Brake Full', 'brake_full', 'mtxe_arr_trig_full'),
        reading_item(6, 'Brake Now', 'brake_now', 'mtxe_arr_trig_now'),
        option_item(7, 'Trigger Point', 'trigger_point', 'mtxe_arr_trigger'),
    ]),
    ('camera', 'Camera', False, [
        option_item(1, 'Field of View', 'field_of_view', 'mtxe_arr_fov'),
        option_item(2, 'More Cameras', 'extra_cameras', 'mtxe_arr_off_on'),
        option_item(3, 'Camera Motion', 'camera_motion', 'mtxe_arr_blur'),   # user 2026-12-27: 'make the camera move slightly with the bike'
        option_item(4, 'FPS Limit', 'fps_limit', 'mtxe_arr_fps_limit'),
        option_item(5, 'VSync', 'vsync', 'mtxe_arr_vsync'),
    ]),
    ('vibration', 'Vibration', False, [
        option_item(1, 'Game Rumble', 'game_rumble', 'mtxe_arr_pct'),
        option_item(2, 'Engine Buzz', 'engine_buzz', 'mtxe_arr_pct'),
        option_item(3, 'Idle Buzz', 'idle_buzz', 'mtxe_arr_pct100'),
        option_item(4, 'Ground Rumble', 'ground_rumble', 'mtxe_arr_off_on'),
        option_item(5, 'Brake Feel', 'brake_feel', 'mtxe_arr_off_on'),
    ]),
    ('xbox', 'Xbox Controller', False, [
        option_item(1, 'Impulse Triggers', 'impulse_triggers', 'mtxe_arr_pct'),
        option_item(2, 'Engine Trigger', 'engine_trigger', 'mtxe_arr_off_on'),
        option_item(3, 'Ground Triggers', 'ground_triggers', 'mtxe_arr_off_on'),
        option_item(4, 'Landing Kicks', 'landing_kicks', 'mtxe_arr_off_on'),
    ]),
    ('ds4', 'DualShock 4', False, [
        option_item(1, 'Lightbar', 'ds4_lightbar', 'mtxe_arr_off_on'),
        option_item(2, 'Lightbar Color', 'ds4_colour', 'mtxe_arr_color'),
        option_item(3, 'Bike Color', 'ds4_bike_colour', 'mtxe_arr_off_on'),
        option_item(4, 'Speaker', 'ds4_speaker', 'mtxe_arr_off_on'),
        option_item(5, 'Speaker Volume', 'ds4_volume', 'mtxe_arr_pct100'),
        option_item(6, 'Menu Sounds', 'ds4_menu_sounds', 'mtxe_arr_pct'),
        option_item(7, 'Engine Sound', 'ds4_engine_sound', 'mtxe_arr_pct'),
        option_item(8, 'Announcer', 'ds4_voices', 'mtxe_arr_pct'),
    ]),
    ('ds5', 'DualSense', False, [
        option_item(1, 'Adaptive Triggers', 'ds5_adaptive', 'mtxe_arr_off_on'),
        option_item(2, 'Lightbar', 'ds5_lightbar', 'mtxe_arr_off_on'),
        option_item(3, 'Lightbar Color', 'ds5_colour', 'mtxe_arr_color'),
        option_item(4, 'Bike Color', 'ds5_bike_colour', 'mtxe_arr_off_on'),
    ]),
]
MAIN_LINKS = [('Display', 'display'), ('Controls', 'controls'), ('Camera', 'camera'), ('Vibration', 'vibration'),
              ('Xbox Controller', 'xbox'), ('DualShock 4', 'ds4'), ('DualSense', 'ds5')]


def help_def():
    o = N('mtxe_help_restart') + EQ + LB + EOL + N('helper_text_elements') + EQ + LA + EOL
    for t in ['\\b7 \\b4 Select', '\\b6 \\b5 Change', '\\bn Back', 'Some need a restart']:
        o += LB + kv('text', S(t)) + RB + EOL
    return o + RA + EOL + RB + EOL


def create_script(name, title, focus, items, help_name, previous, apply=False, logo=None):
    """Clone of motox_create_sound_options_menu. previous=None: remember the caller like the game's pages.
    apply: run MTXE_ApplySettings on entry too (a page with a sub-page: back from it, its changes apply)."""
    o = N(focus) + EQ + I(0) + EOL
    if previous is None:
        o += N('mtxe_menu_previous') + EQ + I(0) + EOL
    o += SCRIPT + N(name) + EOL
    if previous is None:
        o += IF + N('GotParam') + N('launch_previous_menu') + EOL
        o += N('SetGlobalChecksum') + N('mtxe_menu_previous') + kv('value', LOCAL + N('launch_previous_menu')) + EOL
        o += ELSE + EOL
        o += N('GetGlobalChecksum') + N('mtxe_menu_previous') + kv('id', N('launch_previous_menu')) + EOL
        o += ENDIF + EOL
        prev = LOCAL + N('launch_previous_menu')
        o += N('MTXE_ApplySettings') + EOL   # back from a page (Done or Back): apply + save its changes
    else:
        prev = N(previous)
        if apply:
            o += N('MTXE_ApplySettings') + EOL
    o += IF + NOT + N('LevelIs') + N('Load_Paddock') + EOL
    for net in (True, False):   # an online game has a pause menu of its own (it doesn't pause)
        o += (IF + N('InNetGame') if net else ELSE) + EOL
        o += LOCAL + N('pad_start_params') + EQ + LB + EOL
        o += kv('next_menu_script', N('motox_create_network_pause_menu' if net else 'motox_create_pause_menu_and_highlight_continue')) + EOL
        o += RB + EOL
    o += ENDIF + EOL
    o += ENDIF + EOL
    o += N('motox_create_julie_vmenu') + LB + EOL
    o += kv('store_focus_index', N(focus)) + EOL
    o += kv('create_previous_menu', prev) + EOL
    o += kv('pad_start_params', LOCAL + N('pad_start_params')) + EOL
    o += kv('title_text', S(title)) + EOL
    if logo:   # shown instead of the title (hooks in motox_create_julie_vmenu_top_bar)
        o += kv('title_texture', N(logo)) + EOL
    o += kv('floater_offset', N('motox_julie_options_menu_offset')) + EOL
    o += RB + EOL
    o += N('motox_create_help_text') + N(help_name) + EOL
    o += N('kill_start_key_binding') + EOL
    o += N('ForEachIn') + N(items) + kv('do', N('motox_add_item_to_julie_vmenu')) + EOL
    o += N('motox_slide_in_help_text') + EOL
    o += N('motox_slide_in_julie_vmenu') + kv('focus_index', N(focus)) + EOL
    o += ENDSCRIPT + EOL
    return o


def P(x, y): return b'\x1f' + struct.pack('<ff', x, y)   # pair (x,y)


# Help pages for a PlayStation pad: the game's later 'newhelp' art (PS2 retail, 'These help pages can be found in
# the pause menu'), which no script uses. Same layout as motox_help_screen_textures_ps2: one screen per entry,
# each a left and a right half, placed side by side and centred like the other sets (around x 309, top 80).
# Widths = the images' used widths from their Zimg headers (+0x18), which is what the game draws; the extracted
# PNGs are trimmed of their transparent edges and are narrower (229 vs 235: the halves overlapped, user screenshot).
HELP_PS = [('newhelp_controls', 235, 234), ('newhelp_comp', 280, 269), ('newhelp_gate', 235, 234)]


def help_pages_def():
    o = N('mtxe_help_textures_ps') + EQ + LA + EOL
    for base, wl, wr in HELP_PS:
        x = round(309 - (wl + wr) / 2)
        o += LB + EOL + N('screen_pieces') + EQ + LA + EOL
        for side, px in (('L', x), ('R', x + wl)):
            tex = S('TPPMXSprites/HelpScreens/%s_%s' % (base, side))
            spr = N('%s_%s' % (base, side))
            o += (LB + EOL + kv('texture_name', tex) + EOL + kv('sprite_name', spr) + EOL
                  + kv('texture_name_fr', tex) + EOL + kv('sprite_name_fr', spr) + EOL
                  + kv('sprite_pos', P(px, 80)) + EOL + kv('sprite_scale', P(1.0, 1.0)) + EOL + RB + EOL)
        o += RA + EOL + RB + EOL
    return o + RA + EOL


def F(v): return b'\x1a' + struct.pack('<f', v)
RETURN = b'\x29'


# Controller disconnected: the console versions' system error box (motox_new_controller_unplugged in
# MotoxNewControllerUnplugged.qb: dark backdrop, 'WARNING !' dialog, game / music paused), which on PC never
# runs (the engine only sees a pad unplugged on consoles, and its text has no PC case). The plugin runs
# mtxe_controller_unplugged when player 1's controller goes (plugin\src\unplug.cpp) and
# mtxe_controller_reconnected on any key or button; START / Cross in the box run it too. mtxe_unplug_popup tells
# the plugin these scripts are there.
UNPLUG_TEXT = ('The controller has been disconnected.\\n\\nReconnect a controller and press any button, '
               'or press any key to continue with the keyboard and mouse.')


def unplug_def():
    anchor = N('motox_controller_unplugged_anchor')
    o = N('mtxe_unplug_popup') + EQ + I(1) + EOL
    o += SCRIPT + N('mtxe_controller_unplugged') + EOL
    o += IF + N('ScreenElementExists') + kv('id', anchor) + EOL + RETURN + EOL + ENDIF + EOL
    o += N('motox_show_system_error') + EOL
    o += N('motox_create_system_error_dialog_box') + LB + EOL
    o += kv('parent_id', N('core_window')) + EOL
    o += kv('anchor_id', anchor) + EOL
    o += kv('vmenu_id', N('motox_controller_unplugged_vmenu')) + EOL
    o += kv('helper_text_anchor_id', N('motox_controller_unplugged_help')) + EOL
    o += kv('helper_text_bg_rgba', LA + I(0) + I(0) + I(0) + I(128) + RA) + EOL
    o += kv('title', S('Warning !')) + EOL
    o += kv('text', S(UNPLUG_TEXT)) + EOL
    o += kv('buttons', LA + EOL + LB + kv('text', S('OK')) + EOL + kv('pad_action_script', N('nullscript')) + EOL
            + RB + EOL + RA) + EOL
    o += kv('z_priority', I(1000)) + EOL
    o += kv('dialog_width', I(460)) + EOL
    o += kv('delay_input_time', I(1000)) + EOL
    o += N('error_box') + EOL
    o += N('do_not_change_start_key_binding') + EOL
    o += kv('create_dialog_in_background', I(0)) + EOL
    o += RB + EOL
    o += N('SetScreenElementProps') + LB + EOL
    o += kv('id', N('motox_controller_unplugged_vmenu')) + EOL
    o += kv('event_handlers', LA + EOL
            + LB + N('pad_choose') + N('motox_generic_menu_pad_choose_sound') + RB + EOL
            + LB + N('pad_choose') + N('mtxe_controller_reconnected') + RB + EOL
            + LB + N('pad_start') + N('motox_generic_menu_pad_choose_sound') + RB + EOL
            + LB + N('pad_start') + N('mtxe_controller_reconnected') + RB + EOL + RA) + EOL
    o += N('replace_handlers') + EOL
    o += RB + EOL
    o += N('GetLastFocusTarget') + EOL
    o += IF + N('ObjectExists') + kv('id', LOCAL + N('target')) + EOL
    o += N('FireEvent') + kv('type', N('unfocus')) + kv('target', LOCAL + N('target')) + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_controller_reconnected') + EOL
    o += IF + N('ScreenElementExists') + kv('id', anchor) + EOL
    o += N('motox_destroy_dialog_box') + kv('anchor_id', anchor) + N('no_pad_start') + EOL
    o += N('motox_hide_system_error') + EOL
    o += N('DeBounce') + N('X') + kv('time', F(0.3)) + EOL
    o += ENDIF + EOL
    o += N('MTXE_ControllerPopupClosed') + EOL
    o += ENDSCRIPT + EOL
    return o


# Controller mapper warning (plugin\src\mapper.cpp runs mtxe_mapper_warning on an open menu): the same box with two buttons;
# the text comes from the plugin (it names the programs). mtxe_mapper_popup tells the plugin these scripts are there.
# Not through motox_show_system_error: that pauses the game, and on the main menu the buttons then never get the focus.
# Its backdrop is made here instead.
def mapper_def():
    anchor = N('mtxe_mapper_anchor')
    vmenu = N('mtxe_mapper_vmenu')
    back = N('mtxe_mapper_backdrop')
    lt = kv('just', LA + N('left') + N('top') + RA)

    def morph(alpha):
        return N('DoScreenElementMorph') + kv('id', N('root_window')) + kv('alpha', I(alpha)) + EOL

    def event(what):
        return (IF + N('ScreenElementExists') + kv('id', N('current_menu')) + EOL
                + N('FireEvent') + kv('type', N(what)) + kv('target', N('current_menu')) + EOL + ENDIF + EOL)

    def sprite(texture, y, scale, rgba, z):
        return (N('CreateScreenElement') + LB + EOL + kv('type', N('SpriteElement')) + EOL + kv('parent', back) + EOL
                + kv('texture', N(texture)) + EOL + kv('pos', P(0, y)) + EOL + kv('scale', P(*scale)) + EOL + lt + EOL
                + kv('rgba', rgba) + EOL + kv('z_priority', I(z)) + EOL + RB + EOL)

    o = N('mtxe_mapper_popup') + EQ + I(1) + EOL
    o += SCRIPT + N('mtxe_mapper_warning') + EOL
    o += IF + N('ScreenElementExists') + kv('id', anchor) + EOL + RETURN + EOL + ENDIF + EOL
    o += IF + N('MTXE_MapperText') + EOL
    o += event('unfocus') + morph(0)
    o += N('SetScreenElementLock') + kv('id', N('core_window')) + N('off') + EOL
    o += N('CreateScreenElement') + LB + EOL + kv('type', N('ContainerElement')) + EOL + kv('parent', N('core_window')) + EOL
    o += kv('id', back) + EOL + kv('pos', P(0, 0)) + EOL + kv('dims', P(640, 448)) + EOL + lt + EOL + kv('z_priority', I(900)) + EOL + RB + EOL
    o += sprite('LineH', 0, (80, 120), LA + I(24) + I(24) + I(24) + I(128) + RA, 901)
    for y in range(0, 448, 64):
        o += sprite('DialogueBoxM64', y, (160, 1), N('motox_menu_icon_color_neutral'), 902)
    o += N('motox_create_system_error_dialog_box') + LB + EOL
    o += kv('parent_id', N('core_window')) + EOL
    o += kv('anchor_id', anchor) + EOL
    o += kv('vmenu_id', vmenu) + EOL
    o += kv('helper_text_anchor_id', N('mtxe_mapper_help')) + EOL
    o += kv('helper_text_bg_rgba', LA + I(0) + I(0) + I(0) + I(128) + RA) + EOL
    o += kv('title', S('Warning !')) + EOL
    o += kv('text', LOCAL + N('mapper_text')) + EOL
    o += kv('buttons', LA + EOL
            + LB + kv('text', S('OK')) + kv('pad_action_script', N('mtxe_mapper_ok')) + RB + EOL
            + LB + kv('text', S("Don't Show Again")) + kv('pad_action_script', N('mtxe_mapper_never')) + RB + EOL + RA) + EOL
    o += kv('z_priority', I(1000)) + EOL
    o += kv('dialog_width', I(480)) + EOL
    o += kv('delay_input_time', I(1000)) + EOL
    o += N('error_box') + EOL
    o += N('do_not_change_start_key_binding') + EOL
    o += kv('create_dialog_in_background', I(0)) + EOL
    o += RB + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    for name, never in (('mtxe_mapper_ok', 0), ('mtxe_mapper_never', 1)):
        o += SCRIPT + N(name) + EOL
        o += IF + N('ScreenElementExists') + kv('id', anchor) + EOL
        o += N('motox_destroy_dialog_box') + kv('anchor_id', anchor) + N('no_pad_start') + EOL
        o += IF + N('ScreenElementExists') + kv('id', back) + EOL + N('DestroyScreenElement') + kv('id', back) + EOL + ENDIF + EOL
        o += morph(1) + event('focus')
        o += N('DeBounce') + N('X') + kv('time', F(0.3)) + EOL
        o += ENDIF + EOL
        o += N('MTXE_MapperClosed') + kv('never', I(never)) + EOL
        o += ENDSCRIPT + EOL
    return o


# ---- Photo Mode (1.5, user 2026-12-20: Forza Horizon's layout in the game's own menu style) ----------------------
# Pause menu > Photo Mode: the pause menu slides out, mtxe_photo_mode starts photo mode in the plugin
# (plugin\src\photo_mode.cpp, which flies the camera) and opens a julie vmenu page made into a list on the left:
# tabs (LB / RB, run by the plugin as mtxe_photo_tab_<page>), the game's option rows (box with arrows, its icons),
# sliders built from the bike shop's stat bar sprites, the game's title bar and help bar, and its slide-in. The
# plugin lets only the d-pad / arrow keys and Back reach the game while the page is up. Option names (pm_*) and
# list lengths must match photo_mode.cpp.
PHOTO_FILTERS = ['None', 'Black & White', 'Sepia', 'Vintage', 'Vivid', 'Cold', 'Warm', 'Noir', 'Faded', 'Sunset']
# Rider poses (user 2026-12-21, as in Mario Kart World): held tricks' loops, in the order of kPoseAnims in
# plugin\src\photo_mode.cpp (the animations); the game's trick names, shortened to fit the option box.
PHOTO_POSES = ['None', 'Superman', 'Superman Grab', 'Superman One Hand', 'Ladder', 'Can Can', 'Super Can',
               'Suicide Can', 'No Footed Can', 'Disco Can', 'Nac Nac', "9 O'Clock Nac", 'One Handed Nac',
               'Heelclicker', 'Double Heelclicker', 'Cliffhanger', 'Hart Attack', 'Double Hart Attack', 'Lazy Boy',
               'Coffin', 'Dead Body', 'Kiss Of Death', 'Tsunami', 'Indian Air', 'Flatliner', 'Scorpion',
               'Oxecutioner', 'Fender Grab', 'Stripper', 'Cordova', 'Helicopter', 'Bar Hop', 'Shaolin', 'Side Grab']
assert len(PHOTO_POSES) == 34   # pm_pose's count in photo_mode.cpp
PHOTO_LISTS = {
    'mtxe_arr_pm_mode': ['Orbit', 'Free'],
    'mtxe_arr_pm_speed': ['Slow', 'Normal', 'Fast'],
    'mtxe_arr_pm_focus_on': ['Rider', 'Centre'],
    'mtxe_arr_pm_filter': PHOTO_FILTERS,
    'mtxe_arr_pm_off_on': ['Off', 'On'],
    'mtxe_arr_pm_wm_style': ['None', 'Full Color', 'Monochrome'],
    'mtxe_arr_pm_wm_logo': ['MTX Mototrax', 'Better MTX'],
    'mtxe_arr_pm_corner': ['Top Left', 'Top Right', 'Bottom Left', 'Bottom Right'],
    'mtxe_arr_pm_frame': ['None', 'Thin', 'Thick'],
    'mtxe_arr_pm_pose': PHOTO_POSES,
    'mtxe_arr_pm_rider': ['Show', 'Hide'],
}
PHOTO_BARS = (10, 11, 19, 21, 23)   # slider lengths: an empty label per step (the bar shows the value)
PHOTO_ICONS = {'camera': 'IconReplay', 'lens': 'IconOptions', 'effects': 'IconGameOptions', 'watermark': 'IconCustomRider'}
# (page, tab label, items: (label, option, list or slider length))
PHOTO_PAGES = [
    ('camera', 'camera', [('Camera', 'pm_mode', 'mtxe_arr_pm_mode'), ('Zoom', 'pm_zoom', 23), ('Tilt', 'pm_tilt', 19),
                          ('Move Speed', 'pm_speed', 'mtxe_arr_pm_speed'), ('Rider Pose', 'pm_pose', 'mtxe_arr_pm_pose'),
                          ('Rider', 'pm_rider', 'mtxe_arr_pm_rider')]),
    ('lens', 'lens', [('Focus Blur', 'pm_focus', 11), ('Focus On', 'pm_focus_on', 'mtxe_arr_pm_focus_on'),
                      ('Focus Area', 'pm_focus_size', 10), ('Motion Blur', 'pm_motion', 11),
                      ('Background Blur', 'pm_bg_blur', 11), ('Speed Lines', 'pm_lines', 11)]),
    ('effects', 'effects', [('Filter', 'pm_filter', 'mtxe_arr_pm_filter'), ('Exposure', 'pm_exposure', 21),
                            ('Contrast', 'pm_contrast', 21), ('Saturation', 'pm_saturation', 21),
                            ('Vignette', 'pm_vignette', 11), ('Top Shade', 'pm_top_shade', 11),
                            ('Film Grain', 'pm_grain', 11)]),
    ('watermark', 'watermark', [('Watermark', 'pm_wm_style', 'mtxe_arr_pm_wm_style'),
                                ('Logo', 'pm_wm_logo', 'mtxe_arr_pm_wm_logo'),
                                ('Corner', 'pm_wm_corner', 'mtxe_arr_pm_corner'),
                                ('White Frame', 'pm_frame', 'mtxe_arr_pm_frame'),
                                ('Letterbox', 'pm_letterbox', 'mtxe_arr_pm_off_on')]),
]
PHOTO_X, PHOTO_Y, PHOTO_STEP, PHOTO_BOX = 282, 142, 36, 180   # item label position, row step, option box width
# The page is drawn small in the top left (user 2026-12-21: it covered the picture): the list (julie_vmenu) and our
# frame (title, tabs, panel) are laid out as before, then scaled by PHOTO_SCALE and moved to PHOTO_OFFSET (screen).
# The game's slide-ins morph julie_vmenu_foreground back to scale 1, so the scale goes on the elements inside it.
PHOTO_SCALE, PHOTO_OFFSET = 0.6, (7, 12)
PHOTO_PANEL_X, PHOTO_PANEL_Y, PHOTO_PANEL_W = 8, 40, 452
# Tab buttons: the game's button font glyphs. PlayStation: \be \bf = L1 / R1. Xbox: \bg \bh = the old White / Black
# buttons (the Xbox font has no LB / RB; user 2026-12-21: White / Black are fine).
PHOTO_TAB_GLYPHS = {'ps': ('\\be', '\\bf'), 'xbox': ('\\bg', '\\bh')}
PHOTO_HELP_PAD = ['%s tabs', '\\bm take photo', '\\b0 hide', '\\b1 reset', '\\bn back']
# Keyboard: key names drawn by the game's own key-name path (yellow, like every other key name; user 2026-12-21).
# \\bs \\bt \\bu \\bv are codes no game text uses; patches.cpp KeyNameHook names them TAB, H, R, SPACE. \\bn = the
# game's own back key (ESC).
PHOTO_HELP_KEYS = ['\\bs tabs', '\\bv take photo', '\\bt hide', '\\bu reset', '\\bq mouse', '\\bn back']   # \\bq: M in photo mode
# Reset asks first (user 2026-12-21: "add a confirmation before pressing reset"): the help bar becomes these while
# photo_mode.cpp waits for yes (A / Cross; Space, Enter or R) or no (B / Circle; Esc, Backspace).
PHOTO_HELP_RESET_PAD = ['\\bm reset', '\\bn cancel']
PHOTO_HELP_RESET_KEYS = ['\\bv reset', '\\bn cancel']


def cse(*pairs):
    """CreateScreenElement { pairs }"""
    return N('CreateScreenElement') + LB + EOL + b''.join(p + EOL for p in pairs) + RB + EOL


def arr(*names): return LA + b''.join(N(n) for n in names) + RA


def photo_item(idx, text, opt, lst, icon):
    OPT_NAMES.add(opt)
    slider = isinstance(lst, int)
    arr_name = 'mtxe_arr_bar%d' % lst if slider else lst
    gp = kv('mtxe_opt', N(opt))
    if slider:
        gp += kv('option_select_script', N('mtxe_photo_bar')) + kv('option_select_params', LB + kv('mtxe_opt', N(opt)) + RB)
    o = LB + EOL
    o += kv('item_index', I(idx)) + EOL
    o += kv('item_text', S(text)) + EOL
    o += kv('item_icon', S(icon)) + EOL
    o += kv('pad_choose_script', N('nullscript')) + EOL
    # a slider draws its bar when the row is made too (the game's script runs option_select_script on changes only)
    o += kv('init_script', N('mtxe_photo_slider_init' if slider else 'motox_array_option_update')) + EOL
    o += kv('pad_left_script', N('motox_array_option_update')) + EOL
    o += kv('pad_right_script', N('motox_array_option_update')) + EOL
    o += N('has_hmenu') + EOL
    o += kv('option_width', I(PHOTO_BOX)) + EOL
    o += kv('option_array', N(arr_name)) + EOL
    if slider:   # lists go round
        o += N('option_no_wrap') + EOL
    o += kv('option_read_script', N('MTXE_PhotoGet')) + EOL
    o += kv('option_write_script', N('MTXE_PhotoSet')) + EOL
    o += kv('generic_params', LB + gp + RB) + EOL
    return o + RB + EOL


def photo_help_def(name, texts_):
    o = N(name) + EQ + LB + EOL + N('helper_text_elements') + EQ + LA + EOL
    for t in texts_:
        o += LB + kv('text', S(t)) + RB + EOL
    return o + RA + EOL + RB + EOL


def photo_tabs(sel):
    """The tab row above the list: [LB] camera  lens  effects [RB] (Tab on the keyboard), the open one highlighted."""
    def txt(t, rgba, parent=N('mtxe_photo_tabs')):
        return cse(kv('type', N('TextElement')), kv('parent', parent), kv('font', N('MainSmall')), kv('text', S(t)),
                   kv('rgba', N(rgba)), kv('Scale', F(1.0)), N('not_focusable'), N('shadow'),
                   kv('shadow_offs', N('motox_menu_text_shadow_offset')),
                   kv('shadow_rgba', N('motox_menu_text_shadow_color')))
    o = cse(kv('type', N('HMenu')), kv('parent', N('mtxe_photo_frame')), kv('id', N('mtxe_photo_tabs')),
            kv('pos', P(24, 104)), kv('just', arr('left', 'center')), kv('internal_just', arr('left', 'center')),
            kv('padding_scale', F(1.0)), kv('spacing_between', I(14)))
    white = 'motox_menu_info_color_white'
    ps, xb = PHOTO_TAB_GLYPHS['ps'], PHOTO_TAB_GLYPHS['xbox']
    o += IF + N('MTXE_PhotoKeyboard') + EOL + txt('\\bs', white) + ELSE + EOL
    o += IF + N('MTXE_PhotoPlayStation') + EOL + txt(ps[0], white) + ELSE + EOL + txt(xb[0], white) + ENDIF + EOL
    o += ENDIF + EOL
    for k, (_, label, _) in enumerate(PHOTO_PAGES):
        o += txt(label, 'motox_menu_text_color_focused' if k == sel else 'motox_menu_text_color_unfocused')
    o += IF + NOT + N('MTXE_PhotoKeyboard') + EOL
    o += IF + N('MTXE_PhotoPlayStation') + EOL + txt(ps[1], white) + ELSE + EOL + txt(xb[1], white) + ENDIF + EOL
    o += ENDIF + EOL
    return o


def photo_page_script(k, page, items):
    focus = N('mtxe_photo_focus_' + page)
    o = N('mtxe_photo_focus_' + page) + EQ + I(0) + EOL
    o += N('mtxe_photo_items_' + page) + EQ + LA + EOL
    o += b''.join(photo_item(i + 1, t, opt, lst, PHOTO_ICONS[page]) for i, (t, opt, lst) in enumerate(items))
    o += RA + EOL
    o += SCRIPT + N('mtxe_photo_page_' + page) + EOL
    o += N('MTXE_PhotoPage') + kv('page', I(k)) + EOL
    o += N('motox_create_julie_vmenu') + LB + EOL
    o += kv('title_text', S('Photo Mode')) + EOL
    o += N('no_background') + EOL
    o += kv('position_structure', N('mtxe_photo_positions')) + EOL
    o += kv('pad_back_script', N('mtxe_photo_back')) + EOL
    o += kv('pad_back_params', LB + kv('page', I(k)) + RB) + EOL
    o += kv('item_text_scale', P(0.75, 0.85)) + EOL
    o += kv('option_text_scale', P(0.7, 0.8)) + EOL
    o += kv('store_focus_index', focus) + EOL
    o += RB + EOL
    # no full-width title bar: the title goes in the panel, above the tabs
    o += IF + N('ScreenElementExists') + kv('id', N('julie_vmenu_top_bar')) + EOL
    o += N('DestroyScreenElement') + kv('id', N('julie_vmenu_top_bar')) + EOL + ENDIF + EOL
    # our part of the page (title, tabs, panel), at the list's scale
    o += cse(kv('type', N('ContainerElement')), kv('parent', N('julie_vmenu_foreground')), kv('id', N('mtxe_photo_frame')),
             kv('pos', P(*PHOTO_OFFSET)), kv('dims', P(640, 480)), kv('just', arr('left', 'top')),
             kv('internal_just', arr('left', 'top')), kv('Scale', F(PHOTO_SCALE)))
    # the panel behind the list (the game's dialog box art); bottom 14 below the last option box
    o += N('motox_create_generic_background') + LB + EOL + kv('parent', N('mtxe_photo_frame')) + EOL
    o += kv('pos', P(PHOTO_PANEL_X, PHOTO_PANEL_Y)) + EOL
    o += kv('dims', P(PHOTO_PANEL_W, PHOTO_Y + PHOTO_STEP * (len(items) - 1) + 17 + 14 - PHOTO_PANEL_Y)) + EOL
    o += kv('tint', N('motox_menu_icon_color_unfocused')) + EOL + kv('z_depth', I(0)) + EOL + RB + EOL
    o += cse(kv('type', N('TextElement')), kv('parent', N('mtxe_photo_frame')), kv('font', N('MenuTitle')),
             kv('text', S('PHOTO MODE')), kv('pos', P(24, 68)), kv('just', arr('left', 'center')),
             kv('rgba', N('motox_menu_title_text_color')), kv('Scale', P(0.8, 0.9)), kv('z_priority', I(3)), N('shadow'),
             kv('shadow_offs', N('motox_menu_text_shadow_offset')), kv('shadow_rgba', N('motox_menu_text_shadow_color')))
    o += photo_tabs(k)
    o += IF + N('MTXE_PhotoKeyboard') + EOL + N('motox_create_help_text') + N('mtxe_photo_help_keys') + EOL + ELSE + EOL
    o += IF + N('MTXE_PhotoPlayStation') + EOL + N('motox_create_help_text') + N('mtxe_photo_help_ps') + EOL + ELSE + EOL
    o += N('motox_create_help_text') + N('mtxe_photo_help_xbox') + EOL + ENDIF + EOL + ENDIF + EOL
    o += N('ForEachIn') + N('mtxe_photo_items_' + page) + kv('do', N('motox_add_item_to_julie_vmenu')) + EOL
    o += N('DoScreenElementMorph') + LB + kv('id', N('julie_vmenu')) + kv('Scale', F(PHOTO_SCALE)) + RB + EOL
    o += IF + N('GotParam') + N('tab_switch') + EOL
    # another tab: the list slides a little from the left; the title and help bar stay
    o += N('RunScriptOnScreenElement') + kv('id', N('julie_vmenu_foreground')) + N('motox_slide_in_menu_foreground')
    o += kv('params', LB + kv('start_pos', P(296, 240)) + kv('final_pos', P(320, 240)) + kv('time', F(0.15))
            + N('no_sound') + kv('focus_menu_id', N('julie_vmenu')) + kv('focus_item_index', focus) + RB) + EOL
    o += ELSE + EOL
    o += N('motox_slide_in_help_text') + EOL
    o += N('motox_slide_in_julie_vmenu') + kv('focus_index', focus) + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # LB / RB (the plugin runs it)
    o += SCRIPT + N('mtxe_photo_tab_' + page) + EOL
    o += N('motox_generic_menu_pad_left_right_sound') + N('right') + EOL
    o += N('mtxe_photo_page_' + page) + N('tab_switch') + EOL
    o += ENDSCRIPT + EOL
    # the prompts changed (the plugin runs it): the same tab again with the right buttons, no sound
    o += SCRIPT + N('mtxe_photo_restyle_' + page) + EOL
    o += N('mtxe_photo_page_' + page) + N('tab_switch') + EOL
    o += ENDSCRIPT + EOL
    return o


def photo_defs():
    o = b''.join(list_def(n, l) for n, l in PHOTO_LISTS.items())
    o += b''.join(list_def('mtxe_arr_bar%d' % n, [''] * n) for n in PHOTO_BARS)
    # a straight column on the left instead of the game's slanted one (in the list's own units: it is scaled by
    # PHOTO_SCALE from the screen's top left, so the offset is divided by it)
    ox, oy = PHOTO_OFFSET[0] / PHOTO_SCALE, PHOTO_OFFSET[1] / PHOTO_SCALE
    o += N('mtxe_photo_positions') + EQ + LB + EOL
    o += kv('min_total_items', I(1)) + EOL + kv('max_total_items', I(7)) + EOL + kv('xbox_offset', P(0, 0)) + EOL
    for n in range(1, 8):
        o += N('positions_for_%d_items' % n) + EQ + LB + kv('coordinates', LA + b''.join(
            P(ox + PHOTO_X, oy + PHOTO_Y + PHOTO_STEP * i) for i in range(n)) + RA) + RB + EOL
    o += RB + EOL
    o += photo_help_def('mtxe_photo_help_xbox', [t.replace('%s', ''.join(PHOTO_TAB_GLYPHS['xbox'])) for t in PHOTO_HELP_PAD])
    o += photo_help_def('mtxe_photo_help_ps', [t.replace('%s', ''.join(PHOTO_TAB_GLYPHS['ps'])) for t in PHOTO_HELP_PAD])
    o += photo_help_def('mtxe_photo_help_keys', PHOTO_HELP_KEYS)
    o += photo_help_def('mtxe_photo_help_reset_pad', PHOTO_HELP_RESET_PAD)
    o += photo_help_def('mtxe_photo_help_reset_keys', PHOTO_HELP_RESET_KEYS)
    # the pause menu again: online its own
    o += SCRIPT + N('mtxe_pause_menu') + EOL
    o += IF + N('InNetGame') + EOL + N('motox_create_network_pause_menu') + EOL
    o += ELSE + EOL + N('motox_create_pause_menu') + EOL + ENDIF + EOL
    o += ENDSCRIPT + EOL
    # Pause menu > Photo Mode (spawned once the pause menu is gone; the game is still paused)
    o += SCRIPT + N('mtxe_photo_mode') + EOL
    o += IF + N('MTXE_PhotoMode') + EOL
    # the PDA email sound for the shutter: loaded with the goal / freestyle sounds only
    o += N('LoadSound') + S('shared\\goals\\CMP_EML_01') + EOL
    o += N('ForEachIn') + N('motox_bikeshop_textures') + kv('do', N('motox_menu_load_texture')) + EOL
    o += N('mtxe_photo_page_camera') + EOL
    o += ELSE + EOL + N('mtxe_pause_menu') + EOL + ENDIF + EOL
    o += ENDSCRIPT + EOL
    # Back: photo mode ends, the page slides out, the pause menu comes back
    o += SCRIPT + N('mtxe_photo_back') + EOL
    o += N('MTXE_PhotoExit') + EOL
    o += N('motox_leave_julie_vmenu') + kv('next_menu_script', N('mtxe_photo_return')) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_return') + EOL
    o += N('ForEachIn') + N('motox_bikeshop_textures') + kv('do', N('motox_menu_unload_texture')) + EOL
    o += N('mtxe_pause_menu') + EOL
    o += ENDSCRIPT + EOL
    # photo mode couldn't start after all (the plugin runs it): back to the pause menu
    o += SCRIPT + N('mtxe_photo_failed') + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('julie_vmenu_anchor')) + EOL
    o += N('DestroyScreenElement') + kv('id', N('julie_vmenu_anchor')) + EOL + ENDIF + EOL
    o += N('mtxe_photo_return') + EOL
    o += ENDSCRIPT + EOL
    for k, (page, _, items) in enumerate(PHOTO_PAGES):
        o += photo_page_script(k, page, items)
    # slider: the bike shop's stat bar in the option box, between the arrows (run by motox_array_option_update
    # on the item; MTXE_PhotoBar gives the filled width)
    box = LB + LOCAL + N('tag_child_menu_box_id') + kv('child', I(0)) + RB
    o += SCRIPT + N('mtxe_photo_slider_init') + EOL
    o += N('motox_array_option_update') + b'\x2c' + EOL
    o += N('mtxe_photo_bar') + b'\x2c' + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_bar') + EOL
    o += N('GetTags') + EOL
    o += N('MTXE_PhotoBar') + b'\x2c' + EOL   # <...>
    o += IF + N('GotParam') + N('tag_child_menu_box_id') + EOL
    o += N('FormatText') + kv('ChecksumName', N('bar_id')) + S('mtxe_pm_bar_%d') + kv('d', LOCAL + N('tag_grid_x')) + EOL
    o += N('FormatText') + kv('ChecksumName', N('meter_id')) + S('mtxe_pm_meter_%d') + kv('d', LOCAL + N('tag_grid_x')) + EOL
    o += IF + NOT + N('ScreenElementExists') + kv('id', LOCAL + N('bar_id')) + EOL
    o += cse(kv('type', N('ContainerElement')), kv('parent', box), kv('id', LOCAL + N('bar_id')), kv('pos', P(0, 1)),
             kv('dims', P(100, 21)), kv('just', arr('center', 'center')), kv('internal_just', arr('left', 'top')))
    for tex, x, sx in (('BikeShop_StatBarLeft', 0, 1), ('BikeShop_StatBarCenter', 4, 23), ('BikeShop_StatBarRight', 96, 1)):
        o += cse(kv('type', N('SpriteElement')), kv('parent', LOCAL + N('bar_id')), kv('texture', N(tex)),
                 kv('pos', P(x, 0)), kv('Scale', P(sx, 1)), kv('just', arr('left', 'top')),
                 kv('rgba', N('motox_menu_icon_color_neutral')), kv('z_priority', I(5)))
    o += ENDIF + EOL
    # the fill: made again at its new width (as the bike shop makes its meters)
    o += IF + N('ScreenElementExists') + kv('id', LOCAL + N('meter_id')) + EOL
    o += N('DestroyScreenElement') + kv('id', LOCAL + N('meter_id')) + EOL + ENDIF + EOL
    o += N('CreatePair') + kv('id', N('meter_scale')) + kv('x', LOCAL + N('bar_px')) + kv('y', I(1)) + EOL
    o += cse(kv('type', N('SpriteElement')), kv('parent', LOCAL + N('bar_id')), kv('id', LOCAL + N('meter_id')),
             kv('texture', N('BikeShop_StatMeter')), kv('pos', P(2, 2)), kv('Scale', LOCAL + N('meter_scale')),
             kv('just', arr('left', 'top')), kv('rgba', N('motox_menu_upgrade_color_orange')), kv('z_priority', I(7)))
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # camera rows changed by the controls (wheel / Z / X zoom, reset, L3 speed): the Camera tab's rows follow
    o += SCRIPT + N('mtxe_photo_refresh_camera') + EOL
    for i, (_, opt, lst) in enumerate(PHOTO_PAGES[0][2]):
        item = N('MotoxVmenuItem%d' % (i + 1))
        p = kv('mtxe_opt', N(opt))
        if isinstance(lst, int):
            p += kv('option_select_script', N('mtxe_photo_bar')) + kv('option_select_params', LB + kv('mtxe_opt', N(opt)) + RB)
        o += IF + N('ScreenElementExists') + kv('id', item) + EOL
        upd = 'mtxe_photo_slider_init' if isinstance(lst, int) else 'motox_array_option_update'
        o += N('RunScriptOnScreenElement') + kv('id', item) + N(upd) + kv('params', LB + p + RB) + EOL
        o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # a short note at the top right ("saved to Pictures/MTX Mototrax Captures"), fading out; small enough to clear the
    # photo panel in the top left (user 2026-12-21 asked for the folder in it)
    o += SCRIPT + N('mtxe_photo_toast') + EOL
    # not over the reset question (a photo can finish saving while it is up)
    o += IF + N('ScreenElementExists') + kv('id', N('mtxe_photo_reset_text')) + EOL + RETURN + EOL + ENDIF + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('mtxe_photo_toast_text')) + EOL
    o += N('DestroyScreenElement') + kv('id', N('mtxe_photo_toast_text')) + EOL + ENDIF + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('julie_vmenu_anchor')) + EOL
    o += cse(kv('type', N('TextElement')), kv('parent', N('julie_vmenu_anchor')), kv('id', N('mtxe_photo_toast_text')),
             kv('font', N('MainSmall')), kv('text', LOCAL + N('text')), kv('pos', P(616, 72)),
             kv('just', arr('right', 'center')), kv('rgba', N('motox_menu_text_color_focused')), kv('Scale', F(0.72)),
             kv('z_priority', I(10)), N('shadow'), kv('shadow_offs', N('motox_menu_text_shadow_offset')),
             kv('shadow_rgba', N('motox_menu_text_shadow_color')))
    o += N('RunScriptOnScreenElement') + kv('id', N('mtxe_photo_toast_text')) + N('mtxe_photo_toast_fade') + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # reset question: the help bar swapped for yes / no (motox_create_help_text only removes a bar that is there, so
    # the old one goes first), the question where the toasts show
    def help_swap(keys, ps, xbox):
        s = IF + N('ScreenElementExists') + kv('id', N('helper_text_anchor')) + EOL
        s += N('DestroyScreenElement') + kv('id', N('helper_text_anchor')) + EOL + ENDIF + EOL
        s += IF + N('MTXE_PhotoKeyboard') + EOL + N('motox_create_help_text') + N(keys) + EOL + ELSE + EOL
        s += IF + N('MTXE_PhotoPlayStation') + EOL + N('motox_create_help_text') + N(ps) + EOL + ELSE + EOL
        s += N('motox_create_help_text') + N(xbox) + EOL + ENDIF + EOL + ENDIF + EOL
        return s
    o += SCRIPT + N('mtxe_photo_reset_ask') + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('julie_vmenu_anchor')) + EOL
    for el in ('mtxe_photo_toast_text', 'mtxe_photo_reset_text'):
        o += IF + N('ScreenElementExists') + kv('id', N(el)) + EOL + N('DestroyScreenElement') + kv('id', N(el)) + EOL + ENDIF + EOL
    o += cse(kv('type', N('TextElement')), kv('parent', N('julie_vmenu_anchor')), kv('id', N('mtxe_photo_reset_text')),
             kv('font', N('MainSmall')), kv('text', S('reset the camera?')), kv('pos', P(616, 72)),
             kv('just', arr('right', 'center')), kv('rgba', N('motox_menu_text_color_focused')), kv('Scale', F(0.9)),
             kv('z_priority', I(10)), N('shadow'), kv('shadow_offs', N('motox_menu_text_shadow_offset')),
             kv('shadow_rgba', N('motox_menu_text_shadow_color')))
    o += help_swap('mtxe_photo_help_reset_keys', 'mtxe_photo_help_reset_pad', 'mtxe_photo_help_reset_pad')
    o += ENDIF + EOL + ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_reset_done') + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('mtxe_photo_reset_text')) + EOL
    o += N('DestroyScreenElement') + kv('id', N('mtxe_photo_reset_text')) + EOL + ENDIF + EOL
    o += IF + N('ScreenElementExists') + kv('id', N('julie_vmenu_anchor')) + EOL
    o += help_swap('mtxe_photo_help_keys', 'mtxe_photo_help_ps', 'mtxe_photo_help_xbox')
    o += ENDIF + EOL + ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_toast_fade') + EOL
    o += N('wait') + I(3) + N('seconds') + EOL
    o += N('DoMorph') + kv('time', F(0.5)) + kv('alpha', I(0)) + EOL
    o += ENDSCRIPT + EOL
    # background test only (ride=N; the plugin runs it from the main menu): a Free Ride at Travis Compound, as
    # Exhibition > Free Ride > ... > Select Level would start it. Nothing else runs it.
    # First the menu and its textures go, as the game's demo mode does it before a level: without that the menu was drawn
    # with textures the level change had freed (d3d9 crash in 3 of 4 test runs, also with 1.5.0; 2026-12-26).
    leave_menu = (N('ScreenElementSystemCleanup') + EOL + N('motox_unload_temporary_textures') + EOL
                  + N('remove_motox_julie_vmenu_textures_from_ram') + EOL)
    o += SCRIPT + N('mtxe_test_free_ride') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxExhibitionFreeRide') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_free_ride')) + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('motox_change_level_from_menu') + kv('level', N('Load_Compound')) + kv('level_struct', N('level_Compound')) + EOL
    o += ENDSCRIPT + EOL
    # the same at Los Angeles (a Supercross stadium; test option sx: the player's bike went missing in a stadium race)
    o += SCRIPT + N('mtxe_test_free_ride_sx') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxExhibitionFreeRide') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_free_ride')) + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('motox_change_level_from_menu') + kv('level', N('Load_Miami')) + kv('level_struct', N('level_Miami')) + EOL
    o += ENDSCRIPT + EOL
    # free rides at the tracks with water, and the Everglades (test option level=NAME), and in the quarry the start beside its pond
    # (test option place)
    # (the rest: for the light of each place, 2026-12-27)
    for lv in ('RockQuarry', 'Everglades', 'Bayou', 'BuddsCreek', 'Australia', 'Europe', 'Hawaii', 'Portland', 'Redwoods', 'GhostTown', 'Phoenix', 'Denver',
               'Minneapolis', 'Atlanta', 'SaintLouis', 'Daytona', 'Broome', 'Southwick', 'Washougal', 'Freestyle_1', 'Freestyle_2', 'Freestyle_3', 'Freestyle_4', 'Freestyle_5'):
        o += SCRIPT + N('mtxe_test_ride_' + lv) + EOL
        o += leave_menu
        o += N('SetGameType') + N('MotoxExhibitionFreeRide') + EOL + N('SetCurrentGameType') + EOL
        o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_free_ride')) + EOL
        o += N('SetCurrentSkaterProfile') + I(0) + EOL
        o += N('motox_change_level_from_menu') + kv('level', N('Load_' + lv)) + kv('level_struct', N('level_' + lv)) + EOL
        o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_place') + EOL
    o += N('MX_ResetRider') + kv('rider', I(0)) + kv('Node_Name', N('TRG_G_FollowTheLeader_Event06')) + N('on') + EOL
    o += ENDSCRIPT + EOL
    # freestyle at Nixon (test option fs: the score's place on a wide screen)
    o += SCRIPT + N('mtxe_test_freestyle') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxExhibitionFreestyle') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_free_style')) + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('motox_change_level_from_menu') + kv('level', N('load_FreeStyle_2')) + kv('level_struct', N('level_Freestyle_2')) + EOL
    o += ENDSCRIPT + EOL
    # test option fs, during that ride: the score as in a freestyle event, a trick with its points, the points landing
    o += SCRIPT + N('mtxe_test_fs_score') + EOL
    o += N('change') + kv('motox_hud_score', I(1)) + EOL + N('motox_destroy_hud_trick_text') + EOL + N('motox_create_HUD') + EOL
    o += N('SetScreenElementProps') + kv('id', N('total_score_text')) + kv('text', S('1,234,567')) + EOL
    o += N('SetScreenElementProps') + kv('id', N('multiplier_text')) + kv('text', S('X 12')) + EOL
    o += ENDSCRIPT + EOL
    ids = (kv('trick_text_container_id', N('trick_text_container')) + kv('the_trick_text_id', N('da_trick_text'))
           + kv('the_score_pot_text_id', N('the_score_pot_text')) + kv('the_multiplier_id', N('multiplier_text')))
    o += SCRIPT + N('mtxe_test_fs_trick') + EOL   # as the game does it (0x4DFB50)
    o += N('SetScreenElementProps') + kv('id', N('da_trick_text')) + kv('text', S('Superman Seat Grab + Heel Clicker + Nac Nac + One Hander')) + EOL
    o += N('SetScreenElementProps') + kv('id', N('the_score_pot_text')) + kv('text', S('12,500 X 12')) + EOL
    o += N('trick_text_pulse') + ids + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_fs_land') + EOL   # 0x4DFC70
    o += N('trick_text_landed') + ids + kv('total_text_id', N('total_score_text')) + kv('score_string', S('1,384,567')) + EOL
    o += N('perfect_text_land') + kv('text', S('Perfect!')) + EOL
    o += ENDSCRIPT + EOL
    # test option events, during a race: the holeshot's sign and the end-of-race box as the game shows them (script holeShot,
    # motox_create_hud_end_of_race_message)
    o += SCRIPT + N('mtxe_test_holeshot') + EOL
    o += N('motox_display_goal_message') + LB + EOL + kv('pos', P(300, 82)) + EOL + kv('timeout', N('RACEINFO_MESSAGE_TIME')) + EOL
    o += kv('align_top', I(215)) + EOL + kv('message_font', N('MainSmall')) + EOL + kv('backdrop', N('holeShot')) + EOL + kv('fadeTime', I(1)) + EOL
    o += kv('backdrop_pos', P(0, -40)) + EOL + N('no_scale_backdrop') + EOL + kv('backdrop_width', I(302)) + EOL
    o += kv('message_rgba', N('motox_menu_info_color_white')) + EOL + kv('message_scale', P(0.75, 1)) + EOL
    o += kv('message_array', LA + EOL + LB + kv('text', S('Travis Pastrana')) + RB + EOL + RA) + EOL + RB + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_race_over') + EOL
    o += N('motox_create_message_box') + LB + EOL + kv('parent_id', N('motox_hud_rider0')) + EOL + kv('anchor_id', N('motox_hud_race_over0')) + EOL
    o += kv('title_text', S('You finished third!')) + EOL + kv('title_rgba', N('motox_menu_text_color_focused')) + EOL
    o += kv('subtitle_text', S('Press \\bm to continue')) + EOL + kv('subtitle_rgba', N('motox_menu_info_color_white')) + EOL
    o += kv('align_right', I(599)) + EOL + kv('align_bottom', I(411)) + EOL + kv('overall_scale', I(1)) + EOL + RB + EOL
    o += ENDSCRIPT + EOL
    # a race on the first MTX Racing Track (test option psp; only where the player imported their PSP disc: the
    # player's bike went missing there)
    o += SCRIPT + N('mtxe_test_psp_track') + EOL
    o += leave_menu
    o += N('SetGameType') + N('TrackEditorRace') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    # as after a look at Select Rider with your own rider: loaded again, and the bike taken off for the 3D picture
    o += N('SelectCurrentSkater') + kv('name', N('custom')) + N('even_if_already_selected') + EOL
    o += N('motox_remove_bike_parts_from_appearance') + EOL
    o += N('motox_read_pre_created_track_and_launch') + kv('track', S('Simple01.prk')) + EOL
    o += ENDSCRIPT + EOL
    # Select Rider, as Exhibition > Single Race opens it (test option riders: the mouse there)
    o += SCRIPT + N('mtxe_test_cheats') + EOL
    o += N('motox_create_cheat_keyboard') + kv('launch_previous_menu', N('motox_create_options_menu')) + kv('keyboard_title', S('Enter Cheat Code')) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_riders') + EOL
    o += N('motox_start_new_exhibition') + kv('motox_gamemode', N('MotoxExhibitionRace')) + EOL
    o += ENDSCRIPT + EOL
    # an exhibition race there (test option race: 6 riders, the player's bike went missing in a race)
    o += SCRIPT + N('mtxe_test_race_sx') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxExhibitionRace') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_race')) + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('motox_change_level_from_menu') + kv('level', N('Load_Miami')) + kv('level_struct', N('level_Miami')) + EOL
    o += ENDSCRIPT + EOL
    # a ghost race there (test option ghost: its second rider is hidden until there is a run to show)
    o += SCRIPT + N('mtxe_test_ghost') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxExhibitionGhostModeRace') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_race')) + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('motox_change_level_from_menu') + kv('level', N('Load_Miami')) + kv('level_struct', N('level_Miami')) + EOL
    o += ENDSCRIPT + EOL
    # a LAN game of two copies on one PC (test option net, plugin\test\nettest.ps1): one hosts, the other joins its port, the host begins the race
    for name, load, text in (('mtxe_test_net_host', 'Load_Compound', 'Travis Compound'), ('mtxe_test_net_host_sx', 'Load_Daytona', 'Daytona')):
        o += SCRIPT + N(name) + EOL
        o += leave_menu
        o += N('SetGameType') + N('MotoxNet') + EOL + N('SetCurrentGameType') + EOL
        o += N('SetCurrentSkaterProfile') + I(0) + EOL
        o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_race')) + EOL
        o += N('motox_set_rider_bike_manufacturer') + EOL + N('motox_set_rider_bike_appearance') + N('from_career') + N('apply_career_upgrades') + EOL
        o += N('SetNetworkMode') + N('LAN_MODE') + EOL
        o += N('set_preferences_from_ui') + kv('prefs', N('network')) + kv('field', S('level')) + kv('string', S(text)) + kv('checksum', N(load)) + EOL
        o += N('set_preferences_from_ui') + kv('prefs', N('network')) + kv('field', S('network_id')) + kv('string', S('Better MTX')) + EOL
        o += N('chosen_host_game') + N('UpdatePreferenceStrings') + EOL
        o += ENDSCRIPT + EOL
    # Host Game, as its menu does it: a level to ride freely in (Travis Compound as a race crashes: its goals aren't there)
    for name, load, text in (('mtxe_test_net_host_ride', 'Load_Compound', 'Travis Compound'), ('mtxe_test_net_host_bf', 'load_FreeStyle_1', 'Butterfinger')):
        o += SCRIPT + N(name) + EOL
        o += leave_menu
        o += N('SetGameType') + N('MotoxNet') + EOL + N('SetCurrentGameType') + EOL
        o += N('SetCurrentSkaterProfile') + I(0) + EOL
        o += N('Change') + kv('net_game_type_global', I(1)) + EOL + N('Change') + kv('net_game_level_global', I(0)) + EOL
        o += N('Change') + kv('net_race_level_global', I(-1)) + EOL
        o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_free_style')) + EOL
        o += N('motox_set_rider_bike_manufacturer') + EOL + N('motox_set_rider_bike_appearance') + N('from_career') + N('apply_career_upgrades') + EOL
        o += N('SetNetworkMode') + N('LAN_MODE') + EOL
        o += N('set_preferences_from_ui') + kv('prefs', N('network')) + kv('field', S('level')) + kv('string', S(text)) + kv('checksum', N(load)) + EOL
        o += N('set_preferences_from_ui') + kv('prefs', N('network')) + kv('field', S('network_id')) + kv('string', S('Better MTX')) + EOL
        o += N('chosen_host_game') + N('UpdatePreferenceStrings') + EOL
        o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_net_join') + EOL
    o += leave_menu
    o += N('SetGameType') + N('MotoxNet') + EOL + N('SetCurrentGameType') + EOL
    o += N('SetCurrentSkaterProfile') + I(0) + EOL
    o += N('SetGlobalChecksum') + N('motox_select_level_game_type') + kv('value', N('is_motox_race')) + EOL
    o += N('motox_set_rider_bike_manufacturer') + EOL + N('motox_set_rider_bike_appearance') + N('from_career') + N('apply_career_upgrades') + EOL
    o += N('SetNetworkMode') + N('LAN_MODE') + EOL
    o += N('set_preferences_from_ui') + kv('prefs', N('network')) + kv('field', S('network_id')) + kv('string', S('Better MTX')) + EOL
    o += N('SetJoinMode') + N('JOIN_MODE_PLAY') + EOL
    o += N('LeaveServer') + EOL
    o += N('setservermode') + N('off') + EOL
    o += N('JoinServer') + S('127.0.0.1') + I(6150) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_net_race') + EOL
    o += N('spawnscript') + N('motox_start_network_game_request') + kv('NotSessionSpecific', I(1)) + EOL
    o += ENDSCRIPT + EOL
    # Rider Pose (the plugin runs it while paused, then updates the rider's animation): the pose's held trick loop,
    # with the bike's procedural IK the riding animation has (IK_PROC_BIKE_ALL: suspension, wheels, steering)
    o += SCRIPT + N('mtxe_photo_pose') + EOL
    o += IF + N('MTXE_PhotoPoseAnim') + EOL
    o += N('skater') + b'\x42' + N('PlayAnim') + kv('anim', LOCAL + N('anim')) + N('cycle') + kv('blendPeriod', F(0.0)) + kv('UseIK', N('IK_PROC_BIKE_ALL')) + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # Rider: Hide / Show (photo_mode.cpp RiderBody): the game's HideRiderBody / ShowRiderBody without the bike's parts
    o += SCRIPT + N('mtxe_photo_rider_hide') + EOL
    o += N('ForEachIn') + N('master_editable_list') + kv('do', N('mtxe_photo_rider_part')) + kv('params', LB + N('off') + RB) + EOL
    o += ENDSCRIPT + EOL
    # first person: the arms and hands on the handlebar (camera.cpp runs it once the game has hidden the whole rider for the head camera)
    o += SCRIPT + N('mtxe_first_person_arms') + EOL
    parts = ('body', 'motox_rider_m_chest', 'motox_rider_m_shirt', 'motox_rider_m_gloves', 'motox_rider_m_elbow_pads', 'motox_rider_m_pants', 'motox_rider_m_boots', 'motox_rider_m_knee_pads')
    for part in parts:
        o += N('skater') + b'\x42' + N('SwitchOnLOD') + N(part) + EOL
        o += N('skater') + b'\x42' + N('SwitchOnAtomic') + N(part) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_first_person_no_arms') + EOL   # thrown off: hidden again, he would be seen without his head
    for part in parts:
        o += N('skater') + b'\x42' + N('SwitchOffAtomic') + N(part) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_rider_show') + EOL
    o += N('ForEachIn') + N('master_editable_list') + kv('do', N('mtxe_photo_rider_part')) + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_rider_part') + EOL
    o += IF + NOT + N('GotParam') + N('is_bike_part') + EOL
    o += IF + N('GotParam') + N('off') + EOL
    o += N('skater') + b'\x42' + N('SwitchOffLOD') + LOCAL + N('part') + EOL
    o += ELSE + EOL
    o += N('skater') + b'\x42' + N('SwitchOnLOD') + LOCAL + N('part') + EOL
    o += ENDIF + EOL
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # a photo (the plugin runs it): the starting gate dropping (as start_race_setup plays it) for the shutter, the
    # sound of choosing where to race, and the PDA's email sound
    o += SCRIPT + N('mtxe_photo_shutter') + EOL
    o += N('PlaySound') + N('BusHatchClose') + kv('vol', I(350)) + kv('pitch', I(200)) + EOL
    o += N('PlaySound') + N('GoToLoadLevel') + EOL
    o += N('PlaySound') + N('CMP_EML_01') + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_saved') + EOL + N('mtxe_photo_toast') + kv('text', S('saved to Pictures/MTX Mototrax Captures')) + EOL + ENDSCRIPT + EOL
    for name, text in (('camera', 'the mouse moves the camera'), ('buttons', 'the mouse works the buttons')):
        o += SCRIPT + N('mtxe_photo_mouse_' + name) + EOL + N('mtxe_photo_toast') + kv('text', S(text)) + EOL + ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_photo_save_failed') + EOL + N('mtxe_photo_toast') + kv('text', S('the photo could not be saved')) + EOL + ENDSCRIPT + EOL
    return o


# 1.6 (user 2026-12-27): the secret code (konami.cpp) opens everything, as the game's own switch for it does, with a flash and the PDA's email sound;
# and a bath takes the dirt off the rider's clothes that the game puts there when he falls (dirt.cpp), as MOTOX_ResetRiderState does
def extras_def():
    flash = N('mtxe_flash')

    def dirt(name):
        return N('skater') + b'\x42' + N('Obj_ReplaceTexture') + kv('src', S('RiderDirt_001.png')) + kv('dest', S('textures/Dirt/' + name)) + EOL

    gone = IF + N('ScreenElementExists') + kv('id', flash) + EOL + N('DestroyScreenElement') + kv('id', flash) + EOL + ENDIF + EOL
    o = N('mtxe_scripts_16') + EQ + I(1) + EOL
    o += SCRIPT + N('mtxe_konami') + EOL
    o += N('ChangeGlobal') + LB + EOL + kv('path', LB + kv('root', N('motox_cheat_flags')) + RB) + EOL + kv('field', N('unlock_all')) + EOL + kv('value', I(1)) + EOL + RB + EOL
    o += N('loadsound') + S('shared\\goals\\CMP_EML_01') + EOL
    o += N('PlaySound') + N('CMP_EML_01') + kv('vol', I(200)) + EOL
    o += N('spawnscript') + N('mtxe_konami_flash') + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_konami_flash') + EOL + gone
    o += N('SetScreenElementLock') + kv('id', N('core_window')) + N('off') + EOL
    o += (N('CreateScreenElement') + LB + EOL + kv('type', N('SpriteElement')) + EOL + kv('parent', N('core_window')) + EOL + kv('id', flash) + EOL
          + kv('texture', N('LineH')) + EOL + kv('pos', P(0, 0)) + EOL + kv('scale', P(80, 120)) + EOL + kv('just', LA + N('left') + N('top') + RA) + EOL
          + kv('rgba', LA + I(255) + I(255) + I(255) + I(110) + RA) + EOL + kv('z_priority', I(5000)) + EOL + RB + EOL)
    o += N('DoScreenElementMorph') + kv('id', flash) + kv('alpha', I(0)) + kv('time', F(0.45)) + EOL
    o += N('wait') + F(0.5) + N('seconds') + EOL + gone + ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_wash') + EOL + dirt('RiderDirt_001') + N('change') + N('MOTOX_Bail_Count') + EQ + I(0) + EOL + ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_test_fallen') + EOL + dirt('RiderMud_004') + ENDSCRIPT + EOL
    return o


def build_defs():
    o = EOL + b''.join(list_def(n, l) for n, l in OPTION_LISTS.items())
    o += help_pages_def()
    o += unplug_def()
    o += mapper_def()
    o += extras_def()
    o += photo_defs()
    main_items = [link_item(i + 1, t, 'mtxe_create_menu_' + p) for i, (t, p) in enumerate(MAIN_LINKS)]
    parent = {'advanced': 'display', 'lighting': 'advanced', 'effects': 'advanced', 'alerts': 'advanced', 'triggers': 'controls'}   # sub-pages: back goes to this page
    o += items_def('mtxe_menu_items', main_items)
    o += create_script('mtxe_create_menu', NAME, 'mtxe_menu_focus', 'mtxe_menu_items',
                       'motox_generic_help_text_up_down_back', None, logo='BetterMTXLogo')
    # Mouse (mouse.cpp runs it): select the item under the pointer, as motox_switch_to_menu_and_select_first does
    o += SCRIPT + N('mtxe_mouse_focus') + EOL
    o += IF + N('MTXE_MouseTarget') + EOL
    # the controller mapper warning lies over the open menu
    o += IF + N('ScreenElementExists') + kv('id', N('mtxe_mapper_vmenu')) + EOL
    o += N('MTXE_MouseFocused') + EOL
    o += N('FireEvent') + kv('type', N('unfocus')) + kv('target', N('mtxe_mapper_vmenu')) + EOL
    o += N('FireEvent') + kv('type', N('focus')) + kv('target', N('mtxe_mapper_vmenu'))
    o += kv('data', LB + kv('child_id', LOCAL + N('item')) + RB) + EOL
    o += N('motox_generic_menu_pad_up_down_sound') + N('up') + EOL
    o += ELSE + EOL
    # not a greyed out one (locked rider, bike class the rider has no bike in, unlock-first menu items)
    o += LOCAL + N('item') + b'\x42' + N('GetTags') + EOL
    o += IF + NOT + N('GotParam') + N('tag_not_focusable') + EOL + N('MTXE_MouseFocused') + EOL
    o += N('FireEvent') + kv('type', N('unfocus')) + kv('target', N('current_menu')) + EOL
    # the on-screen keyboard (cheat codes, names): rows of keys, selected as its own jump to Done does
    o += IF + N('GotParam') + N('row') + EOL
    o += N('SetScreenElementProps') + kv('id', LOCAL + N('row')) + kv('focus_child_id', LOCAL + N('item')) + EOL
    o += N('FireEvent') + kv('type', N('focus')) + kv('target', N('current_menu'))
    o += kv('data', LB + kv('child_id', LOCAL + N('row')) + RB) + EOL
    o += N('keyboard_change_key_sound') + EOL
    o += ELSE + EOL
    o += N('FireEvent') + kv('type', N('focus')) + kv('target', N('current_menu'))
    o += kv('data', LB + kv('child_id', LOCAL + N('item')) + RB) + EOL
    # Select Rider: its focus script ignores a focus that didn't come from a left / right press, once a rider is shown
    o += IF + N('ScreenElementExists') + kv('id', N('select_rider_hmenu')) + EOL
    o += N('GetGlobalChecksum') + N('motox_selected_rider_name') + kv('id', N('mtxe_shown_rider')) + EOL
    o += IF + NOT + N('ChecksumEquals') + kv('a', LOCAL + N('item')) + kv('b', LOCAL + N('mtxe_shown_rider')) + EOL
    o += N('RunScriptOnScreenElement') + kv('id', LOCAL + N('item')) + N('motox_select_rider_hmenu_item_recv_focus')
    o += kv('params', LB + N('increment') + RB) + EOL
    o += ENDIF + EOL + ENDIF + EOL
    # the sound the controller makes there: left / right on Select Rider and Select Bike, up / down elsewhere
    o += LOCAL + N('mtxe_row') + EQ + I(0) + EOL
    for row in ('select_rider_hmenu', 'bikeshop_hmenu'):
        o += IF + N('ScreenElementExists') + kv('id', N(row)) + EOL + LOCAL + N('mtxe_row') + EQ + I(1) + EOL + ENDIF + EOL
    o += IF + b'' + LOCAL + N('mtxe_row') + EQ + I(1) + b'' + EOL
    o += N('motox_generic_menu_pad_left_right_sound') + N('right') + EOL
    o += ELSE + EOL
    o += N('motox_generic_menu_pad_up_down_sound') + N('up') + EOL
    o += ENDIF + EOL
    o += ENDIF + EOL   # GotParam row
    o += ENDIF + EOL
    o += ENDIF + EOL   # the warning
    o += ENDIF + EOL
    o += ENDSCRIPT + EOL
    # Trigger Calibration: the readings (the plugin runs it when one changes)
    o += SCRIPT + N('mtxe_refresh_triggers') + EOL
    for row, opt in ((3, 'gas_now'), (6, 'brake_now')):
        item = N('MotoxVmenuItem%d' % row)
        o += IF + N('ScreenElementExists') + kv('id', item) + EOL
        o += N('RunScriptOnScreenElement') + kv('id', item) + N('motox_array_option_update')
        o += kv('params', LB + kv('mtxe_opt', N(opt)) + RB) + EOL + ENDIF + EOL
    o += ENDSCRIPT + EOL
    # Lighting: Supersampling and Sharpening again (the plugin runs it: Sharpening goes with Supersampling, and the card can refuse a size)
    o += SCRIPT + N('mtxe_refresh_steering') + EOL
    item = N('MotoxVmenuItem7')
    o += IF + N('ScreenElementExists') + kv('id', item) + EOL
    o += N('RunScriptOnScreenElement') + kv('id', item) + N('motox_array_option_update')
    o += kv('params', LB + kv('mtxe_opt', N('steer_sensitivity')) + RB) + EOL + ENDIF + EOL
    o += ENDSCRIPT + EOL
    o += SCRIPT + N('mtxe_refresh_picture') + EOL
    for row, opt in ((6, 'supersampling'), (7, 'sharpening')):
        item = N('MotoxVmenuItem%d' % row)
        o += IF + N('ScreenElementExists') + kv('id', item) + EOL
        o += N('RunScriptOnScreenElement') + kv('id', item) + N('motox_array_option_update')
        o += kv('params', LB + kv('mtxe_opt', N(opt)) + RB) + EOL + ENDIF + EOL
    o += ENDSCRIPT + EOL
    for pid, title, restart, items in PAGES:
        o += items_def('mtxe_items_' + pid, items)
        o += create_script('mtxe_create_menu_' + pid, title, 'mtxe_focus_' + pid, 'mtxe_items_' + pid,
                           'mtxe_help_restart' if restart else 'motox_generic_help_text_up_down_left_right_back',
                           'mtxe_create_menu_' + parent[pid] if pid in parent else 'mtxe_create_menu',
                           apply=pid in parent.values())
    return o


# The Options page item, inserted right after the Sound Options item:
#   ... next_menu_script = motox_create_sound_options_menu EOL } EOL } EOL   <- here
ANCHOR = N('next_menu_script') + EQ + N('motox_create_sound_options_menu') + EOL + RB + EOL + RB + EOL
NAME = 'Better MTX Options'   # until 1.2.0: 'MTX Enhanced', 1.2.0-1.4: 'Better MTX'


def options_item(text):
    return (N('motox_add_item_to_julie_vmenu') + LB + EOL
            + kv('item_index', I(11)) + EOL
            + kv('item_text', S(text)) + EOL
            + kv('item_icon', S('IconGameOptions')) + EOL
            + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_options_menu')) + EOL
                 + kv('next_menu_script', N('mtxe_create_menu')) + EOL + RB) + EOL
            + RB + EOL)


ITEM = options_item(NAME)
ITEM_OLD = options_item('MTX Enhanced')   # the items before the renames: setup treats such a file as an earlier install
ITEM_OLD2 = options_item('Better MTX')
DEFS = build_defs()
NAMES = b''.join(b'\x2b' + struct.pack('<I', C(n)) + n.encode() + b'\0'
                 for n in sorted(NAMES_USED) if n.lower().startswith('mtxe') or n in OPT_NAMES)


# ---- menu location hooks (Discord status: which menu the player is in) ----------------------------------
# Each: (file, anchor, inserted bytes, insert after the anchor?). The plugin's MTXE_MenuTitle takes title_text
# (a menu's title, from motox_create_julie_vmenu's own parameters) or mtxe_menu_closed.
ELLIPSIS = b'\x2c'
HELP_ITEM = (N('motox_add_item_to_julie_vmenu') + LB + EOL
             + kv('item_index', I(11)) + EOL
             + kv('item_text', S('Help')) + EOL
             + kv('item_icon', S('IconPractice')) + EOL
             + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_pause_menu')) + EOL
                  + kv('next_menu_script', N('motox_create_help_menu')) + EOL + RB) + EOL
             + RB + EOL)


def logo_sprite(pos, rgba, z):
    return cse(kv('type', N('SpriteElement')), kv('parent', LOCAL + N('container_id')), kv('texture', LOCAL + N('title_logo')),
               kv('pos', pos), kv('Scale', F(1.0)), kv('just', arr('left', 'center')), kv('rgba', N(rgba)), kv('z_priority', I(z)))


HOOKS = [
    # A menu's own logo in the title bar (1.6, the Better MTX page's: user 2026-12-26 "better mtx icon on menu just like
    # homepage"): motox_create_julie_vmenu hands title_texture on as title_logo, but the bar only knows a title or MTXLogo.
    #   if GotParam title_logo -> our two sprites, placed like MTXLogo; else -> the game's title code; endif
    ('scripts\\MotoX\\MotoxJulieVmenu.qb',
     IF + N('GotParam') + N('title_text') + EOL + N('GetUpperCaseString'),
     IF + N('GotParam') + N('title_logo') + EOL
     + logo_sprite(P(30, 65), 'motox_menu_info_color_white', 6) + logo_sprite(P(33, 68), 'motox_menu_text_shadow_color', 5)
     + ELSE + EOL, False),
    # (two line ends: "endif, line end" alone is already in front of it, which setup would take for this hook)
    ('scripts\\MotoX\\MotoxJulieVmenu.qb',
     N('GetScreenElementDims') + kv('id', LOCAL + N('id')) + EOL,
     ENDIF + EOL + EOL, False),
    ('scripts\\MotoX\\MotoxMenus.qb',
     N('LoadTexture') + N('no_vram_alloc') + S('TPPMXSprites/NewShell/MainMenu/MTXLogo') + EOL,
     N('LoadTexture') + N('no_vram_alloc') + S('TPPMXSprites/NewShell/MainMenu/BetterMTXLogo') + EOL, True),
    ('scripts\\MotoX\\MotoxJulieVmenu.qb',          # create: right before 'if GotParam create_previous_menu'
     IF + N('GotParam') + N('create_previous_menu') + EOL,
     N('MTXE_MenuTitle') + ELLIPSIS + EOL, False),
    ('scripts\\MotoX\\MotoxJulieVmenu.qb',          # leave: first line of motox_leave_julie_vmenu
     SCRIPT + N('motox_leave_julie_vmenu') + EOL,
     N('MTXE_MenuTitle') + N('mtxe_menu_closed') + EOL, True),
    ('scripts\\MotoX\\MotoxMenusLaptop.qb',         # Career PDA opens
     SCRIPT + N('motox_create_pda_background') + EOL,
     N('MTXE_MenuTitle') + kv('title_text', S('Career PDA')) + EOL, True),
    ('scripts\\MotoX\\MotoxMenusLaptop.qb',         # and closes
     SCRIPT + N('motox_exit_laptop_hub_menu') + EOL,
     N('MTXE_MenuTitle') + N('mtxe_menu_closed') + EOL, True),
    # Created tracks and the PSP's MTX Racing Tracks start without Select Bike. Select Rider and Edit Rider take the
    # bike off a custom rider for the 3D picture, so the player rode without one there (the game's own bug; user
    # 2026-12-21 and 2026-12-26). Give it back as the Track Editor does; split screen has chosen both bikes.
    ('scripts\\MotoX\\MotoxMenusMain.qb',
     N('motox_change_level_from_menu') + kv('level', N('Load_TrackEditorPlayLevel')),
     IF + NOT + N('TestGameType') + N('Motox2PlayerTrackEditor') + EOL
     + N('motox_set_rider_bike_appearance') + kv('player', I(0)) + N('from_career') + N('apply_career_upgrades') + EOL
     + ENDIF + EOL, False),
    # Pause menu > Help (the game's own help pages; only its demo build's pre-race hints opened them), right
    # after the Options item (item_index 10; 12 is Dirt Wurx USA).
    ('scripts\\MotoX\\MotoxMenusMain.qb',
     kv('launch_previous_menu', N('motox_create_pause_menu')) + EOL + kv('next_menu_script', N('motox_create_options_menu'))
     + EOL + RB + EOL + RB + EOL,
     HELP_ITEM, True),
    # Pause menu > Photo Mode (1.5), right after Help: left like Help (the menu is destroyed, then mtxe_photo_mode is
    # spawned; the game stays paused). Item index 13 (12 is Dirt Wurx USA). Not in online games (not paused there)
    # or split screen (one free camera). The vmenu has layouts for up to 10 items; the most today is 9 + this.
    ('scripts\\MotoX\\MotoxMenusMain.qb',
     HELP_ITEM,
     IF + NOT + N('InNetGame') + EOL
     + IF + NOT + N('InSplitScreenGame') + EOL
     + N('motox_add_item_to_julie_vmenu') + LB + EOL
     + kv('item_index', I(13)) + EOL
     + kv('item_text', S('Photo Mode')) + EOL
     + kv('item_icon', S('IconReplay')) + EOL
     + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_pause_menu')) + EOL
          + kv('next_menu_script', N('mtxe_photo_mode')) + EOL + RB) + EOL
     + RB + EOL
     + ENDIF + EOL + ENDIF + EOL, True),
    # The online pause menu (host and client, LAN and internet) > Better MTX Options, Photo Mode (1.7; user 2026-12-29: "some bettermtx features dont carry
    # over"), before Quit Game. The game doesn't pause there, so neither does Photo Mode. Its items go up to 5, Quit Game is 99.
    ('scripts\\MotoX\\MotoxMenusNetwork.qb',
     N('motox_add_item_to_julie_vmenu') + LB + EOL + kv('item_index', I(99)) + EOL + kv('item_text', S('Quit Game')) + EOL
     + kv('item_icon', S('IconQuit')) + EOL + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_network_pause_menu')) + EOL
                                                 + kv('next_menu_script', N('motox_quit_network_game_chosen'))),
     b''.join(N('motox_add_item_to_julie_vmenu') + LB + EOL + kv('item_index', I(i)) + EOL + kv('item_text', S(t)) + EOL + kv('item_icon', S(icon)) + EOL
              + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_network_pause_menu')) + EOL
                   + kv('next_menu_script', N(script)) + EOL + RB) + EOL + RB + EOL
              for i, t, icon, script in ((8, NAME, 'IconGameOptions', 'mtxe_create_menu'), (9, 'Photo Mode', 'IconReplay', 'mtxe_photo_mode'))), False),
    # The board behind Select Rider, Select Bike and the Trick Book is made for 4:3: on a wide screen the track looked out at both sides (user
    # 2026-12-27: "the trick book looks weird").
    ('scripts\\MotoX\\Paddock.qb',
     kv('CameraZ', I(-480)) + EOL + kv('anglex', I(0)) + EOL,   # (it is given Scale = 3 above this; the later one counts)
     kv('Scale', F(4.2)) + EOL, True),
    # motox_display_help_screen: pick the pages for player 1's controller (after the platform switch, which on PC
    # leaves the PS2 set): PlayStation pad -> the PS2 retail pages, anything else -> the Xbox pages.
    ('scripts\\MotoX\\MotoxMenusMain.qb',
     N('GetArraySize') + N('motox_help_screen_texture_array') + EOL + LOCAL + N('max_screen'),
     IF + N('MTXE_PlayStationPad') + EOL
     + N('Change') + kv('motox_help_screen_texture_array', N('mtxe_help_textures_ps')) + EOL
     + ELSE + EOL
     + N('Change') + kv('motox_help_screen_texture_array', N('motox_help_screen_textures_xbox')) + EOL
     + ENDIF + EOL, False),
]


def apply_hooks(name, b):
    changed = False
    for fn, anchor, ins, after in HOOKS:
        if fn.lower() != name.lower():
            continue
        assert b.count(anchor) == 1, 'hook anchor not found exactly once in ' + fn
        pos = b.index(anchor)
        at = pos + (len(anchor) if after else 0)
        if (b[at:at + len(ins)] if after else b[pos - len(ins):pos]) == ins:
            continue
        b = b[:at] + ins + b[at:]
        changed = True
    return b, changed


def hooks_header(arr):
    out = ''
    rows = []
    for k, (fn, anchor, ins, after) in enumerate(HOOKS):
        out += arr(f'kHookAnchor{k}', anchor) + arr(f'kHookInsert{k}', ins)
        tail = '\\\\' + fn.split('\\')[-1].lower()
        rows.append(f'    {{"{tail}", kHookAnchor{k}, sizeof kHookAnchor{k}, kHookInsert{k}, sizeof kHookInsert{k}, '
                    f'{"true" if after else "false"}}},\n')
    out += ('struct MenuHook { const char* file; const unsigned char* anchor; unsigned anchorLen; '
            'const unsigned char* insert; unsigned insertLen; bool after; };\n')
    return out + 'const MenuHook kMenuHooks[] = {\n' + ''.join(rows) + '};\n'


def patch_qb(b):
    if ITEM in b:
        return b, False
    assert b.count(ANCHOR) == 1, 'Sound Options item not found exactly once'
    assert b[-1] == 0
    at = b.index(ANCHOR) + len(ANCHOR)
    return b[:at] + ITEM + b[at:-1] + DEFS + NAMES + b'\0', True


def fps_delta_header(arr):
    # The old known community-built archive has a trusted SHA-256 but may not be present when building Setup.
    # Removing just these exact generated additions from a candidate must reproduce that prior digest.
    items = next(items for page, _, _, items in PAGES if page == 'camera')
    chunks = [('kFpsLimitList', list_def('mtxe_arr_fps_limit', OPTION_LISTS['mtxe_arr_fps_limit'])),
              ('kFpsVSyncList', list_def('mtxe_arr_vsync', OPTION_LISTS['mtxe_arr_vsync'])),
              ('kFpsLimitRow', items[-2]), ('kFpsVSyncRow', items[-1])]
    names = [('kFpsLimitListName', 'mtxe_arr_fps_limit'), ('kFpsVSyncListName', 'mtxe_arr_vsync'),
             ('kFpsLimitName', 'fps_limit'), ('kFpsVSyncName', 'vsync')]
    chunks += [(key, b'\x2b' + struct.pack('<I', C(name)) + name.encode() + b'\0') for key, name in names]
    return ''.join(arr(name, data) for name, data in chunks)


def main():
    if sys.argv[1] == '--header':
        arr = lambda name, data: f'const unsigned char {name}[{len(data)}] = {{' + ','.join(
            f'0x{x:02X}' for x in data) + '};\n'
        open(sys.argv[2], 'w').write('// Generated by tools\\menu_settings.py: Options > Better MTX pages for MotoxMenusMain.qb.\n'
                                     + arr('kSettingsAnchor', ANCHOR) + arr('kSettingsItem', ITEM) + arr('kSettingsItemOld', ITEM_OLD) + arr('kSettingsItemOld2', ITEM_OLD2)
                                     + arr('kSettingsDefs', DEFS) + arr('kSettingsNames', NAMES)
                                     + hooks_header(arr) + fps_delta_header(arr))
        print('header written', len(ITEM), len(DEFS), len(NAMES))
        return
    ver, entries = thpre.read_pre(sys.argv[1])
    hit = [e for e in entries if e['name'].lower() == ENTRY.lower()]
    assert len(hit) == 1, 'MotoxMenusMain.qb not found'
    e = hit[0]
    new, changed = patch_qb(e['data'])
    if changed:
        e['data'] = new
        e['raw'] = None
    for x in entries:
        hooked, hc = apply_hooks(x['name'], x['data'])
        if hc:
            x['data'] = hooked
            x['raw'] = None
            changed = True
    thpre.write_pre(sys.argv[2], ver, entries)
    print('patched' if changed else 'already patched', len(e['data']))


if __name__ == '__main__':
    main()
