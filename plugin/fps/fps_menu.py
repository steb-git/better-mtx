"""Build the FPS Limit and VSync rows with BetterMTX's own QB encoder."""
import menu_settings as qb

LIMITS = [('Display', 1), ('60', 60), ('75', 75), ('90', 90), ('120', 120), ('144', 144), ('165', 165), ('240', 240),
          ('360', 360), ('Unlimited', 0)]

items = next(items for page, _, _, items in qb.PAGES if page == 'camera')
assert len(items) + 2 <= 7, 'Camera needs two free rows before Done'
page = qb.items_def('mtxe_items_camera', items)



def emit(name, data):
    print('constexpr BYTE %s[] = {%s};' % (name, ','.join(map(str, data))))


def option(index, title, key, command, labels):
    array = 'mtx_fps_' + key
    qb.OPTION_LISTS[array] = labels
    row = qb.option_item(index, title, array, array)
    for old, new in [('MTXE_GetOption', command + 'Read'), ('MTXE_SetOption', command + 'Write')]:
        assert row.count(qb.N(old)) == 1
        row = row.replace(qb.N(old), qb.N(new))
    emit(key + 'List', qb.list_def(array, labels))
    emit(key + 'Row', row)


emit('cameraPage', page)
option(len(items) + 1, 'FPS Limit', 'limit', 'MTXFPS', [label for label, _ in LIMITS])
option(len(items) + 2, 'VSync', 'vsync', 'MTXVSync', ['Auto', 'On', 'Off'])
print('constexpr int limits[] = {%s};' % ','.join(str(value) for _, value in LIMITS))
print('constexpr size_t beforeDone = %d;' % page.index(qb.done_item()))
