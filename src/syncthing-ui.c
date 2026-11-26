#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

enum item {
    ITEM_ENABLED,
    ITEM_UPDATE,
    ITEM_PORT,
    ITEM_CONTENT,
    ITEM_NETWORK,
    ITEM_SLEEP,
    ITEM_SHUTDOWN,
    ITEM_SCAN,
    ITEM_EXIT,
    ITEM_COUNT
};

static const char *option_keys[] = {"content_finish", "network_connect", "sleep", "shutdown"};

struct info {
    int known;
    int enabled;
    int running;
    int folders;
    int devices;
    char address[64];
    char id[80];
    char state[32];
    char version[32];
};

static char app_dir[1024];
static char helper[1100];
static int port = 7070;
static int options[4] = {1, 1, 1, 1};

static struct info info;
static char pending[32];
static int busy;
static int quitting;
static SDL_mutex *lock;
static SDL_cond *wake;

static char toast[160];
static Uint32 toast_until;

static void set_toast(const char *text) {
    snprintf(toast, sizeof(toast), "%s", text);
    toast_until = SDL_GetTicks() + 2500;
}

static void path_in_app(char *out, size_t size, const char *name) {
    snprintf(out, size, "%s/%s", app_dir, name);
}

static void load_settings(void) {
    char path[1100];
    path_in_app(path, sizeof(path), "port");
    FILE *file = fopen(path, "r");
    if (file) {
        int value = 0;
        if (fscanf(file, "%d", &value) == 1 && value > 0 && value < 65536) port = value;
        fclose(file);
    }

    path_in_app(path, sizeof(path), "options");
    file = fopen(path, "r");
    if (!file) return;

    char line[128];
    while (fgets(line, sizeof(line), file)) {
        for (int i = 0; i < 4; i++) {
            size_t length = strlen(option_keys[i]);
            if (strncmp(line, option_keys[i], length) == 0 && line[length] == '=')
                options[i] = line[length + 1] == '1';
        }
    }
    fclose(file);
}

static void save_settings(void) {
    char path[1100];
    path_in_app(path, sizeof(path), "port");
    FILE *file = fopen(path, "w");
    if (file) {
        fprintf(file, "%d\n", port);
        fclose(file);
    }

    path_in_app(path, sizeof(path), "options");
    file = fopen(path, "w");
    if (!file) return;
    for (int i = 0; i < 4; i++) fprintf(file, "%s=%d\n", option_keys[i], options[i]);
    fclose(file);
    sync();
}

static void request(const char *command) {
    SDL_LockMutex(lock);
    snprintf(pending, sizeof(pending), "%s", command);
    busy = 1;
    SDL_CondSignal(wake);
    SDL_UnlockMutex(lock);
}

static void read_info(struct info *out) {
    char command[1200];
    snprintf(command, sizeof(command), "sh \"%s\" info 2>/dev/null", helper);

    memset(out, 0, sizeof(*out));
    FILE *pipe = popen(command, "r");
    if (!pipe) return;

    char line[256];
    while (fgets(line, sizeof(line), pipe)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *value = strchr(line, '=');
        if (!value) continue;
        *value++ = '\0';

        if (!strcmp(line, "enabled")) out->enabled = atoi(value);
        else if (!strcmp(line, "running")) out->running = atoi(value);
        else if (!strcmp(line, "folders")) out->folders = atoi(value);
        else if (!strcmp(line, "devices")) out->devices = atoi(value);
        else if (!strcmp(line, "address")) snprintf(out->address, sizeof(out->address), "%s", value);
        else if (!strcmp(line, "id")) snprintf(out->id, sizeof(out->id), "%s", value);
        else if (!strcmp(line, "state")) snprintf(out->state, sizeof(out->state), "%s", value);
        else if (!strcmp(line, "version")) snprintf(out->version, sizeof(out->version), "%s", value);
    }
    pclose(pipe);
    out->known = 1;
}

static int worker(void *unused) {
    (void) unused;
    int first = 1;

    for (;;) {
        char command[32] = "";

        SDL_LockMutex(lock);
        if (!pending[0] && !quitting && !first) SDL_CondWaitTimeout(wake, lock, 3000);
        first = 0;
        int leaving = quitting;
        snprintf(command, sizeof(command), "%s", pending);
        pending[0] = '\0';
        SDL_UnlockMutex(lock);

        if (command[0]) {
            char line[1200];
            snprintf(line, sizeof(line), "sh \"%s\" %s >/dev/null 2>&1", helper, command);
            int status = system(line);
            int code = status == -1 ? -1 : WEXITSTATUS(status);

            if (!strcmp(command, "update")) {
                switch (code) {
                    case 0: set_toast("Syncthing is installed and up to date"); break;
                    case 3: set_toast("Syncthing is already the latest version"); break;
                    case 4: set_toast("The download did not pass its checksum, nothing was changed"); break;
                    default: set_toast("Could not reach GitHub, check the network connection"); break;
                }
            } else if (!strcmp(command, "enable") && code != 0) {
                set_toast("Download Syncthing before turning it on");
            }
        }

        if (leaving) break;

        struct info fresh;
        read_info(&fresh);

        SDL_LockMutex(lock);
        info = fresh;
        if (!pending[0]) busy = 0;
        SDL_UnlockMutex(lock);
    }

    return 0;
}

static TTF_Font *open_font(int size) {
    const char *fonts[] = {
        "/opt/muos/share/font/internal/Noto Sans.ttf",
        "/opt/muos/share/font/internal/Inter.ttf",
        "/opt/muos/share/font/JetBrainsMono/JetBrainsMono-Medium.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    };

    for (size_t i = 0; i < SDL_arraysize(fonts); i++) {
        TTF_Font *font = TTF_OpenFont(fonts[i], size);
        if (font) return font;
    }
    return NULL;
}

static SDL_Renderer *renderer;

static int draw_text(TTF_Font *font, const char *text, int x, int y, SDL_Color colour, int align_right) {
    if (!text || !*text) return 0;

    SDL_Surface *surface = TTF_RenderUTF8_Blended(font, text, colour);
    if (!surface) return 0;

    SDL_Texture *texture = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_Rect rect = {align_right ? x - surface->w : x, y, surface->w, surface->h};
    int width = surface->w;
    SDL_FreeSurface(surface);
    if (!texture) return 0;

    SDL_RenderCopy(renderer, texture, NULL, &rect);
    SDL_DestroyTexture(texture);
    return width;
}

static const char *on_off(int value) {
    return value ? "On" : "Off";
}

static int valid_port(int value) {
    return value >= 1024 && value <= 65535 && value != 22000 && value != 21027;
}

int main(int argc, char *argv[]) {
    snprintf(app_dir, sizeof(app_dir), "%s", argc > 1 ? argv[1] : ".");
    snprintf(helper, sizeof(helper), "%s/syncthing.sh", app_dir);
    load_settings();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) return 1;
    if (TTF_Init() != 0) return 1;

    SDL_DisplayMode mode;
    int width = 640;
    int height = 480;
    if (SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0) {
        width = mode.w;
        height = mode.h;
    }

    SDL_Window *window = SDL_CreateWindow(
        "Syncthing", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, width, height, SDL_WINDOW_FULLSCREEN
    );
    if (!window) return 1;

    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) return 1;
    SDL_GetRendererOutputSize(renderer, &width, &height);
    SDL_ShowCursor(SDL_DISABLE);

    int text_size = height / 26;
    if (text_size < 11) text_size = 11;
    TTF_Font *font = open_font(text_size);
    TTF_Font *title_font = open_font(text_size * 3 / 2);
    TTF_Font *small_font = open_font(text_size * 4 / 5);
    if (!font || !title_font || !small_font) return 1;

    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);

    lock = SDL_CreateMutex();
    wake = SDL_CreateCond();
    busy = 1;
    SDL_Thread *thread = SDL_CreateThread(worker, "syncthing", NULL);

    const SDL_Color text_colour = {230, 230, 230, 255};
    const SDL_Color dim_colour = {150, 150, 150, 255};
    const SDL_Color accent_colour = {255, 199, 44, 255};
    const SDL_Color good_colour = {46, 183, 116, 255};
    const SDL_Color dark_colour = {20, 20, 20, 255};

    int selected = 0;
    int editing = 0;
    int edit_digit = 0;
    char edit_value[6] = "";
    int running = 1;
    int held = 0;
    Uint32 repeat_at = 0;

    while (running) {
        int action = 0;
        SDL_Event event;

        while (SDL_PollEvent(&event)) {
            int key = 0;
            if (event.type == SDL_QUIT) running = 0;
            if (event.type == SDL_CONTROLLERDEVICEADDED) SDL_GameControllerOpen(event.cdevice.which);
            if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                switch (event.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_DPAD_UP: key = 'u'; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: key = 'd'; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: key = 'l'; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: key = 'r'; break;
                    case SDL_CONTROLLER_BUTTON_A: key = 'a'; break;
                    case SDL_CONTROLLER_BUTTON_B: key = 'b'; break;
                    case SDL_CONTROLLER_BUTTON_START: key = 'a'; break;
                    case SDL_CONTROLLER_BUTTON_BACK: key = 'b'; break;
                    default: break;
                }
            }
            if (event.type == SDL_CONTROLLERBUTTONUP) held = 0;
            if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                switch (event.key.keysym.sym) {
                    case SDLK_UP: key = 'u'; break;
                    case SDLK_DOWN: key = 'd'; break;
                    case SDLK_LEFT: key = 'l'; break;
                    case SDLK_RIGHT: key = 'r'; break;
                    case SDLK_RETURN:
                    case SDLK_SPACE: key = 'a'; break;
                    case SDLK_ESCAPE:
                    case SDLK_BACKSPACE: key = 'b'; break;
                    default: break;
                }
            }
            if (event.type == SDL_KEYUP) held = 0;
            if (key) {
                action = key;
                held = (key == 'u' || key == 'd' || key == 'l' || key == 'r') ? key : 0;
                repeat_at = SDL_GetTicks() + 400;
            }
        }

        if (!action && held && SDL_TICKS_PASSED(SDL_GetTicks(), repeat_at)) {
            action = held;
            repeat_at = SDL_GetTicks() + 90;
        }

        if (editing) {
            switch (action) {
                case 'l': edit_digit = edit_digit > 0 ? edit_digit - 1 : 4; break;
                case 'r': edit_digit = edit_digit < 4 ? edit_digit + 1 : 0; break;
                case 'u': edit_value[edit_digit] = edit_value[edit_digit] == '9' ? '0' : edit_value[edit_digit] + 1; break;
                case 'd': edit_value[edit_digit] = edit_value[edit_digit] == '0' ? '9' : edit_value[edit_digit] - 1; break;
                case 'b':
                    editing = 0;
                    set_toast("Port left unchanged");
                    break;
                case 'a': {
                    int value = atoi(edit_value);
                    if (!valid_port(value)) {
                        set_toast("Choose a port from 1024 to 65535, other than 21027 and 22000");
                        break;
                    }
                    editing = 0;
                    if (value != port) {
                        port = value;
                        save_settings();
                        request("restart");
                        set_toast("Web port changed");
                    }
                    break;
                }
                default: break;
            }
        } else {
            switch (action) {
                case 'u': selected = selected > 0 ? selected - 1 : ITEM_COUNT - 1; break;
                case 'd': selected = selected < ITEM_COUNT - 1 ? selected + 1 : 0; break;
                case 'b': running = 0; break;
                case 'l':
                case 'r':
                case 'a':
                    if (selected == ITEM_ENABLED) {
                        SDL_LockMutex(lock);
                        int enabled = info.enabled;
                        int installed = info.version[0] != '\0';
                        SDL_UnlockMutex(lock);
                        if (!enabled && !installed) {
                            set_toast("Download Syncthing before turning it on");
                        } else {
                            request(enabled ? "disable" : "enable");
                            set_toast(enabled ? "Turning Syncthing off" : "Turning Syncthing on");
                        }
                    } else if (selected == ITEM_UPDATE && action == 'a') {
                        request("update");
                        set_toast("Checking GitHub for the latest Syncthing");
                    } else if (selected == ITEM_PORT && action == 'a') {
                        snprintf(edit_value, sizeof(edit_value), "%05d", port);
                        edit_digit = 0;
                        editing = 1;
                    } else if (selected >= ITEM_CONTENT && selected <= ITEM_SHUTDOWN) {
                        int index = selected - ITEM_CONTENT;
                        options[index] = !options[index];
                        save_settings();
                        request("hooks");
                    } else if (selected == ITEM_SCAN && action == 'a') {
                        SDL_LockMutex(lock);
                        int active = info.running;
                        SDL_UnlockMutex(lock);
                        if (active) {
                            request("scan");
                            set_toast("Asked Syncthing to look for changes");
                        } else {
                            set_toast("Syncthing is not running");
                        }
                    } else if (selected == ITEM_EXIT && action == 'a') {
                        running = 0;
                    }
                    break;
                default: break;
            }
        }

        struct info shown;
        int working;
        SDL_LockMutex(lock);
        shown = info;
        working = busy;
        SDL_UnlockMutex(lock);

        SDL_SetRenderDrawColor(renderer, 24, 24, 28, 255);
        SDL_RenderClear(renderer);

        int margin = width / 20;
        int y = height / 30;
        draw_text(title_font, "Syncthing", margin, y, accent_colour, 0);
        if (working) draw_text(small_font, "Working...", width - margin, y + text_size / 3, dim_colour, 1);
        y += TTF_FontLineSkip(title_font) + height / 60;

        char port_text[32];
        if (editing) {
            snprintf(port_text, sizeof(port_text), "%s", edit_value);
        } else {
            snprintf(port_text, sizeof(port_text), "%d", port);
        }

        const char *labels[ITEM_COUNT] = {
            "Syncthing", shown.known && !shown.version[0] ? "Download Syncthing" : "Update Syncthing", "Web Port", "Sync After Content", "Sync On Network Connect",
            "Sync Before Sleep", "Sync Before Shutdown", "Sync Now", "Exit",
        };
        const char *values[ITEM_COUNT] = {
            shown.known ? on_off(shown.enabled) : "...", !shown.known ? "..." : shown.version[0] ? shown.version : "Not installed", port_text, on_off(options[0]), on_off(options[1]),
            on_off(options[2]), on_off(options[3]), "", "",
        };

        int row_height = TTF_FontLineSkip(font) + height / 80;
        for (int i = 0; i < ITEM_COUNT; i++) {
            if (i == selected) {
                SDL_Rect bar = {margin / 2, y - height / 160, width - margin, row_height};
                SDL_SetRenderDrawColor(renderer, accent_colour.r, accent_colour.g, accent_colour.b, 255);
                SDL_RenderFillRect(renderer, &bar);
            }
            SDL_Color colour = i == selected ? dark_colour : text_colour;
            draw_text(font, labels[i], margin, y, colour, 0);

            if (i == ITEM_PORT && editing) {
                int x = width - margin;
                for (int digit = 4; digit >= 0; digit--) {
                    char single[2] = {edit_value[digit], '\0'};
                    int w = 0;
                    TTF_SizeUTF8(font, single, &w, NULL);
                    x -= w;
                    if (digit == edit_digit) {
                        SDL_Rect cursor = {x - 2, y, w + 4, TTF_FontHeight(font)};
                        SDL_SetRenderDrawColor(renderer, dark_colour.r, dark_colour.g, dark_colour.b, 255);
                        SDL_RenderFillRect(renderer, &cursor);
                        draw_text(font, single, x, y, accent_colour, 0);
                    } else {
                        draw_text(font, single, x, y, colour, 0);
                    }
                }
            } else {
                SDL_Color value_colour = colour;
                if (i == ITEM_ENABLED && i != selected && shown.enabled) value_colour = good_colour;
                draw_text(font, values[i], width - margin, y, value_colour, 1);
            }
            y += row_height;
        }

        y += height / 60;
        SDL_SetRenderDrawColor(renderer, 70, 70, 76, 255);
        SDL_RenderDrawLine(renderer, margin, y, width - margin, y);
        y += height / 60;

        char line[256];
        int small_skip = TTF_FontLineSkip(small_font);
        if (!shown.known) {
            draw_text(small_font, "Checking Syncthing...", margin, y, dim_colour, 0);
        } else if (!shown.version[0]) {
            draw_text(small_font, "Status: Not installed, select Download Syncthing", margin, y, dim_colour, 0);
        } else if (!shown.running) {
            draw_text(small_font, shown.enabled ? "Status: Starting or stopped" : "Status: Off", margin, y, dim_colour, 0);
        } else {
            snprintf(
                line, sizeof(line), "Status: %s, %d folder%s, %d device%s",
                strcmp(shown.state, "idle") == 0 ? "Up to date" : "Syncing", shown.folders,
                shown.folders == 1 ? "" : "s", shown.devices, shown.devices == 1 ? "" : "s"
            );
            draw_text(small_font, line, margin, y, good_colour, 0);
        }
        y += small_skip;

        if (shown.address[0]) {
            snprintf(line, sizeof(line), "Open http://%s:%d in a browser to set it up", shown.address, port);
        } else {
            snprintf(line, sizeof(line), "Connect to a network to set it up in a browser on port %d", port);
        }
        draw_text(small_font, line, margin, y, text_colour, 0);
        y += small_skip;

        if (shown.running && shown.id[0]) {
            char first[48] = "";
            char second[48] = "";
            size_t length = strlen(shown.id);
            size_t split = length > 31 ? 31 : length;
            snprintf(first, sizeof(first), "Device ID: %.*s", (int) split, shown.id);
            if (length > split) snprintf(second, sizeof(second), "%s", shown.id + split + (shown.id[split] == '-'));
            draw_text(small_font, first, margin, y, dim_colour, 0);
            y += small_skip;
            draw_text(small_font, second, margin + text_size * 4, y, dim_colour, 0);
        }

        const char *hint = editing ? "Up/Down Digit   Left/Right Move   A Save   B Cancel"
                                   : "A Select   Left/Right Change   B Exit";
        draw_text(small_font, hint, margin, height - small_skip - height / 40, dim_colour, 0);

        if (toast[0] && !SDL_TICKS_PASSED(SDL_GetTicks(), toast_until)) {
            int w = 0;
            int h = 0;
            TTF_SizeUTF8(small_font, toast, &w, &h);
            SDL_Rect box = {(width - w) / 2 - margin / 2, height - small_skip * 3, w + margin, h + height / 60};
            SDL_SetRenderDrawColor(renderer, 50, 50, 56, 255);
            SDL_RenderFillRect(renderer, &box);
            draw_text(small_font, toast, (width - w) / 2, box.y + height / 120, text_colour, 0);
        }

        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    SDL_LockMutex(lock);
    quitting = 1;
    SDL_CondSignal(wake);
    SDL_UnlockMutex(lock);
    SDL_WaitThread(thread, NULL);

    TTF_CloseFont(font);
    TTF_CloseFont(title_font);
    TTF_CloseFont(small_font);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
