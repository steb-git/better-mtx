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
    'mtxe_arr_window': ['Windowed', 'Borderless', 'Fullscreen'],
    'mtxe_arr_winsize': ['Fit Screen', '720p', '900p', '1080p', '1440p', '2160p', 'Custom'],
    'mtxe_arr_icons': ['Auto', 'PlayStation', 'Xbox', 'Keyboard'],
    'mtxe_arr_layout': ['Triggers', 'Classic', 'PS2'],
    'mtxe_arr_pct': ['Off'] + [str(v) for v in range(10, 151, 10)],          # 16
    'mtxe_arr_pct100': ['Off'] + [str(v) for v in range(10, 101, 10)],       # 11
    'mtxe_arr_deadzone': [str(v) for v in range(0, 31, 2)],                  # 16
    'mtxe_arr_trigger': [str(v) for v in range(5, 51, 5)],                   # 10
    'mtxe_arr_color': ['Yellow', 'Orange', 'Red', 'Pink', 'Purple', 'Blue', 'Cyan', 'Green', 'White', 'Custom'],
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
    if len(OPTION_LISTS[arr]) > 4 and arr != 'mtxe_arr_color':
        o += N('option_no_wrap') + EOL
    o += kv('option_read_script', N('MTXE_GetOption')) + EOL
    o += kv('option_write_script', N('MTXE_SetOption')) + EOL
    o += kv('generic_params', LB + kv('mtxe_opt', N(opt)) + RB) + EOL
    return o + RB + EOL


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


def link_item(idx, text, script):
    o = LB + EOL
    o += kv('item_index', I(idx)) + EOL
    o += kv('item_text', S(text)) + EOL
    o += kv('item_icon', S('IconGameOptions')) + EOL
    o += kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('mtxe_create_menu')) + EOL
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
PAGES = [
    ('display', 'Display', False, [
        option_item(1, 'Window Mode', 'window_mode', 'mtxe_arr_window'),
        option_item(2, 'Window Size', 'window_size', 'mtxe_arr_winsize'),
        option_item(3, 'Button Icons', 'button_icons', 'mtxe_arr_icons'),
        option_item(4, 'Stretch UI', 'stretch_ui', 'mtxe_arr_off_on'),
        brightness_item(5, 'Game Brightness', 'game'),
        brightness_item(6, 'UI Brightness', 'ui'),
        option_item(7, 'Discord Status', 'discord', 'mtxe_arr_off_on'),
        option_item(8, 'Skip Intro', 'skip_intro', 'mtxe_arr_off_on'),
    ]),
    ('controls', 'Controls', False, [
        option_item(1, 'Layout', 'layout', 'mtxe_arr_layout'),
        option_item(2, 'Split Players', 'split_players', 'mtxe_arr_off_on'),
        option_item(3, 'Stick Deadzone', 'stick_deadzone', 'mtxe_arr_deadzone'),
        option_item(4, 'Trigger Point', 'trigger_point', 'mtxe_arr_trigger'),
        option_item(5, 'Analog Triggers', 'analog_triggers', 'mtxe_arr_off_on'),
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
MAIN_LINKS = [('Display', 'display'), ('Controls', 'controls'), ('Vibration', 'vibration'),
              ('Xbox Controller', 'xbox'), ('DualShock 4', 'ds4'), ('DualSense', 'ds5')]


def help_def():
    o = N('mtxe_help_restart') + EQ + LB + EOL + N('helper_text_elements') + EQ + LA + EOL
    for t in ['\\b7 \\b4 Select', '\\b6 \\b5 Change', '\\bn Back', 'Some need a restart']:
        o += LB + kv('text', S(t)) + RB + EOL
    return o + RA + EOL + RB + EOL


def create_script(name, title, focus, items, help_name, previous):
    """Clone of motox_create_sound_options_menu. previous=None: remember the caller like the game's pages."""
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
    o += IF + NOT + N('LevelIs') + N('Load_Paddock') + EOL
    o += LOCAL + N('pad_start_params') + EQ + LB + EOL
    o += kv('next_menu_script', N('motox_create_pause_menu_and_highlight_continue')) + EOL
    o += RB + EOL
    o += ENDIF + EOL
    o += N('motox_create_julie_vmenu') + LB + EOL
    o += kv('store_focus_index', N(focus)) + EOL
    o += kv('create_previous_menu', prev) + EOL
    o += kv('pad_start_params', LOCAL + N('pad_start_params')) + EOL
    o += kv('title_text', S(title)) + EOL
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


def build_defs():
    o = EOL + b''.join(list_def(n, l) for n, l in OPTION_LISTS.items())
    o += help_pages_def()
    o += unplug_def()
    main_items = [link_item(i + 1, t, 'mtxe_create_menu_' + p) for i, (t, p) in enumerate(MAIN_LINKS)]
    o += items_def('mtxe_menu_items', main_items)
    o += create_script('mtxe_create_menu', NAME, 'mtxe_menu_focus', 'mtxe_menu_items',
                       'motox_generic_help_text_up_down_back', None)
    for pid, title, restart, items in PAGES:
        o += items_def('mtxe_items_' + pid, items)
        o += create_script('mtxe_create_menu_' + pid, title, 'mtxe_focus_' + pid, 'mtxe_items_' + pid,
                           'mtxe_help_restart' if restart else 'motox_generic_help_text_up_down_left_right_back',
                           'mtxe_create_menu')
    return o


# The Options page item, inserted right after the Sound Options item:
#   ... next_menu_script = motox_create_sound_options_menu EOL } EOL } EOL   <- here
ANCHOR = N('next_menu_script') + EQ + N('motox_create_sound_options_menu') + EOL + RB + EOL + RB + EOL
NAME = 'Better MTX'      # until 1.2.0: 'MTX Enhanced'


def options_item(text):
    return (N('motox_add_item_to_julie_vmenu') + LB + EOL
            + kv('item_index', I(11)) + EOL
            + kv('item_text', S(text)) + EOL
            + kv('item_icon', S('IconGameOptions')) + EOL
            + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_options_menu')) + EOL
                 + kv('next_menu_script', N('mtxe_create_menu')) + EOL + RB) + EOL
            + RB + EOL)


ITEM = options_item(NAME)
ITEM_OLD = options_item('MTX Enhanced')   # the item before the rename: setup treats such a file as an earlier install
DEFS = build_defs()
NAMES = b''.join(b'\x2b' + struct.pack('<I', C(n)) + n.encode() + b'\0'
                 for n in sorted(NAMES_USED) if n.lower().startswith('mtxe') or n in OPT_NAMES)


# ---- menu location hooks (Discord status: which menu the player is in) ----------------------------------
# Each: (file, anchor, inserted bytes, insert after the anchor?). The plugin's MTXE_MenuTitle takes title_text
# (a menu's title, from motox_create_julie_vmenu's own parameters) or mtxe_menu_closed.
ELLIPSIS = b'\x2c'
HOOKS = [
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
    # Pause menu > Help (the game's own help pages; only its demo build's pre-race hints opened them), right
    # after the Options item (item_index 10; 12 is Dirt Wurx USA).
    ('scripts\\MotoX\\MotoxMenusMain.qb',
     kv('launch_previous_menu', N('motox_create_pause_menu')) + EOL + kv('next_menu_script', N('motox_create_options_menu'))
     + EOL + RB + EOL + RB + EOL,
     N('motox_add_item_to_julie_vmenu') + LB + EOL
     + kv('item_index', I(11)) + EOL
     + kv('item_text', S('Help')) + EOL
     + kv('item_icon', S('IconPractice')) + EOL
     + kv('pad_choose_params', LB + EOL + kv('launch_previous_menu', N('motox_create_pause_menu')) + EOL
          + kv('next_menu_script', N('motox_create_help_menu')) + EOL + RB) + EOL
     + RB + EOL, True),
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


def main():
    if sys.argv[1] == '--header':
        arr = lambda name, data: f'const unsigned char {name}[{len(data)}] = {{' + ','.join(
            f'0x{x:02X}' for x in data) + '};\n'
        open(sys.argv[2], 'w').write('// Generated by tools\\menu_settings.py: Options > Better MTX pages for MotoxMenusMain.qb.\n'
                                     + arr('kSettingsAnchor', ANCHOR) + arr('kSettingsItem', ITEM) + arr('kSettingsItemOld', ITEM_OLD)
                                     + arr('kSettingsDefs', DEFS) + arr('kSettingsNames', NAMES)
                                     + hooks_header(arr))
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
