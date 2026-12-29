#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb.h>

uint64_t hearth_screen_list(uint8_t *, uint64_t);
uint64_t hearth_screen_open(uint64_t);
int32_t hearth_screen_grab(uint64_t, uint8_t *, uint64_t);
void hearth_screen_close(uint64_t);

static xcb_connection_t *client;
static xcb_screen_t *screen;
static xcb_window_t window;
static uint8_t rgba[1280 * 720 * 4];

static void replace_window(uint32_t color, uint16_t width)
{
    if (window) xcb_destroy_window(client, window);
    else window = xcb_generate_id(client);
    xcb_create_window(client, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, width, 240, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_BACK_PIXEL, &color);
    xcb_change_property(client, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 6, "Sample");
    xcb_map_window(client, window);
    free(xcb_get_input_focus_reply(client, xcb_get_input_focus(client), NULL));
}

static uint64_t select_window(void)
{
    uint8_t sources[16384];
    uint64_t size = hearth_screen_list(sources, sizeof(sources));
    for (uint64_t i = 0; i + 12 <= size;) {
        uint32_t length;
        uint64_t id;
        memcpy(&id, sources + i, sizeof(id));
        memcpy(&length, sources + i + 8, sizeof(length));
        assert(i + 12 + length <= size);
        if (length == 6 && !memcmp(sources + i + 12, "Sample", 6)) return id;
        i += 12 + length;
    }
    abort();
}

int main(void)
{
    client = xcb_connect(NULL, NULL);
    assert(!xcb_connection_has_error(client));
    screen = xcb_setup_roots_iterator(xcb_get_setup(client)).data;
    replace_window(0xff0000, 320);
    uint64_t choice = select_window();
    replace_window(0x0000ff, 320);
    assert(!hearth_screen_open(choice));
    uint64_t handle = hearth_screen_open(select_window());
    assert(handle && hearth_screen_grab(handle, rgba, sizeof(rgba)) == 1);
    assert(rgba[(360 * 1280 + 640) * 4 + 2] == 255);
    uint32_t width = 480;
    xcb_configure_window(client, window, XCB_CONFIG_WINDOW_WIDTH, &width);
    free(xcb_get_input_focus_reply(client, xcb_get_input_focus(client), NULL));
    assert(hearth_screen_grab(handle, rgba, sizeof(rgba)) == 1);
    replace_window(0xff0000, 640);
    assert(!hearth_screen_grab(handle, rgba, sizeof(rgba)));
    hearth_screen_close(handle);
    xcb_disconnect(client);
}
