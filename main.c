#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#define NOB_STRIP_PREFIX
#define NOB_IMPLEMENTATION
#include "nob.h"
#undef Log_Level

#define LOG_IMPLEMENTATION
#include "log.h"

#define CONTROLLER_IMPLEMENTATION
#define INPUT_IMPLEMENTATION
#define CONFIG_IMPLEMENTATION
#define NET_IMPLEMENTATION
#include "config.h"
#include "input.h"
#include "controller.h"
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>
#include <libevdev-1.0/libevdev/libevdev.h>

#define KBX_CONFIG_DIR "/.local/share/kbx/configs"

static inline double math_remap(
        double v,
        double in_lo,
        double in_hi,
        double out_lo,
        double out_hi) {
        return out_lo + (v - in_lo) / (in_hi - in_lo) * (out_hi - out_lo);
}

static const char *config_resolve_path(const char *path) {
        struct stat st;
        if (stat(path, &st) == 0)
                return path;

        const char *home = getenv("HOME");
        if (!home)
                return NULL;

        static char resolved[PATH_MAX];
        snprintf(resolved, sizeof(resolved),
                        "%s" KBX_CONFIG_DIR "/%s", home, path);

        if (stat(resolved, &st) == 0)
                return resolved;

        snprintf(resolved, sizeof(resolved),
                        "%s" KBX_CONFIG_DIR "/%s.cfg", home, path);

        if (stat(resolved, &st) == 0)
                return resolved;

        return NULL;
}

static const char *config_user_dir(void) {
        const char *home = getenv("HOME");
        if (!home) {
                log_error("HOME is not set");
                return NULL;
        }

        static char dir[4096];

        snprintf(dir, sizeof(dir), "%s/.local", home);
        if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
                log_error("failed to create %s: %s", dir, strerror(errno));
                return NULL;
        }

        snprintf(dir, sizeof(dir), "%s/.local/share", home);
        if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
                log_error("failed to create %s: %s", dir, strerror(errno));
                return NULL;
        }

        snprintf(dir, sizeof(dir), "%s/.local/share/kbx", home);
        if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
                log_error("failed to create %s: %s", dir, strerror(errno));
                return NULL;
        }

        snprintf(dir, sizeof(dir), "%s" KBX_CONFIG_DIR, home);
        if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
                log_error("failed to create %s: %s", dir, strerror(errno));
                return NULL;
        }

        return dir;
}

static const char *SAMPLE_CONFIG =
"NAME=My Controller                        \n "
"VENDOR=0x045e                             \n "
"PRODUCT=0x028e                            \n "
"VERSION=0x0110                            \n "
"                                          \n "
"# ---- Face buttons ----                  \n "
"# BTN_SOUTH (A)                           \n "
"BTN_SOUTH=KEY_Z                           \n "
"# BTN_EAST  (B)                           \n "
"BTN_EAST=KEY_X                            \n "
"# BTN_NORTH (X)                           \n "
"BTN_NORTH=KEY_C                           \n "
"# BTN_WEST  (Y)                           \n "
"BTN_WEST=KEY_V                            \n "
"                                          \n "
"# ---- D-Pad ----                         \n "
"# ABS_HAT0X: left = -32768, right = 32767 \n "
"ABS_HAT0X=KEY_LEFT:-32768,KEY_RIGHT:32767 \n "
"# ABS_HAT0Y: up = -32768, down = 32767    \n "
"ABS_HAT0Y=KEY_UP:-32768,KEY_DOWN:32767    \n "
"                                          \n "
"# ---- Left stick ----                    \n "
"ABS_X=KEY_A:-32768,KEY_D:32767            \n "
"ABS_Y=KEY_W:-32768,KEY_S:32767            \n "
"BTN_TL=KEY_Q                              \n "
"                                          \n "
"# ---- Right stick ----                   \n "
"ABS_RX=                                   \n "
"ABS_RY=                                   \n "
"BTN_TR=KEY_E                              \n "
"                                          \n "
"# ---- Triggers ----                      \n "
"ABS_Z=                                    \n "
"ABS_RZ=                                   \n "
"                                          \n "
"# ---- Menu buttons ----                  \n "
"BTN_SELECT=KEY_TAB                        \n "
"BTN_START=KEY_ENTER                       \n "
"                                          \n "
"# ---- Thumb clicks ----                  \n "
"BTN_THUMBL=                               \n "
"BTN_THUMBR=                               \n ";

static int run_edit(const char *name) {
        const char *cfg_dir = config_user_dir();
        if (!cfg_dir)
                return 1;

        static char path[4096];
        const char *dot = strrchr(name, '.');
        if (dot && strcmp(dot, ".cfg") == 0)
                snprintf(path, sizeof(path), "%s/%s", cfg_dir, name);
        else
                snprintf(path, sizeof(path), "%s/%s.cfg", cfg_dir, name);

        struct stat st;
        bool is_new = (stat(path, &st) != 0);

        if (is_new) {
                FILE *f = fopen(path, "w");
                if (!f) {
                        log_error("failed to create %s: %s", path, strerror(errno));
                        return 1;
                }
                fputs(SAMPLE_CONFIG, f);
                fclose(f);
                log_info("created %s", path);
        } else {
                log_info("editing %s", path);
        }

        const char *editor = getenv("VISUAL");
        if (!editor || editor[0] == '\0')
                editor = getenv("EDITOR");
        if (!editor || editor[0] == '\0')
                editor = "vi";

        execlp(editor, editor, path, (char *)NULL);

        log_error("failed to launch editor '%s': %s", editor, strerror(errno));
        return 1;
}

typedef struct {
        Config     *config;
        Controller *controller;

        bool     keys[KEY_MAX + 1];
        uint32_t key_seq[KEY_MAX + 1];
        uint32_t seq_counter;
} Mapper;

static void mapper_process(Mapper *mapper, const Input_Event *event) {
        if (event->code <= KEY_MAX) {
                mapper->keys[event->code] = event->value != 0;
                if (event->value != 0)
                        mapper->key_seq[event->code] = ++mapper->seq_counter;
                else
                        mapper->key_seq[event->code] = 0;
        }

        int      axis_values  [ABS_MAX + 1] = {0};
        int      button_values[KEY_MAX + 1] = {0};
        uint32_t axis_seq     [ABS_MAX + 1] = {0};

        for (size_t i = 0; i < mapper->config->bindings.count; ++i) {
                Binding *binding = &mapper->config->bindings.items[i];

                for (size_t j = 0; j < binding->mappings.count; ++j) {
                        Input_Map *map = &binding->mappings.items[j];

                        if (map->input_code > KEY_MAX)
                                continue;

                        if (!mapper->keys[map->input_code])
                                continue;

                        if (binding->output_code >= BTN_MISC &&
                            binding->output_code <= BTN_TRIGGER_HAPPY40) {
                                button_values[binding->output_code] = 1;

                                const char *in_code = libevdev_event_code_get_name(EV_KEY, map->input_code);
                                const char *out_code = libevdev_event_code_get_name(EV_KEY, binding->output_code);

                                if (event->value != HOLDING) {
                                        log_map("KEY %s -> BTN %s",
                                                in_code,
                                                out_code);
                                }
                        } else {
                                uint32_t seq = mapper->key_seq[map->input_code];

                                if (seq > axis_seq[binding->output_code]) {
                                        axis_seq[binding->output_code]   = seq;
                                        axis_values[binding->output_code] = (int)map->value;

                                        const char *in_code = libevdev_event_code_get_name(EV_KEY, map->input_code);
                                        const char *out_code = libevdev_event_code_get_name(EV_ABS, binding->output_code);

                                        if (event->value != HOLDING) {
                                                log_map("KEY %s -> ABS %s (%.2f)",
                                                        in_code,
                                                        out_code,
                                                        math_remap(map->value, INT16_MAX, INT16_MIN, -1, 1));
                                        }
                                }
                        }
                }
        }

        for (int code = BTN_MISC; code <= BTN_TRIGGER_HAPPY40; ++code)
                controller_button(mapper->controller, code, button_values[code]);

        for (int code = ABS_X; code <= ABS_MAX; ++code)
                controller_axis(mapper->controller, code, axis_values[code]);

        controller_sync(mapper->controller);
}

static void on_input_local(const Input_Event *event, void *user_data) {
        Mapper *mapper = user_data;

        const char *in_code = libevdev_event_code_get_name(EV_KEY, event->code);

        if (event->value != HOLDING) {
                log_event("code=%s value=%d", in_code, event->value);
        }

        mapper_process(mapper, event);
}

static bool args_flag(int argc, char **argv, const char *flag) {
        for (int i = 0; i < argc; ++i)
                if (strcmp(argv[i], flag) == 0)
                        return true;
        return false;
}

static const char *args_value(int argc, char **argv, const char *flag) {
        for (int i = 0; i + 1 < argc; ++i)
                if (strcmp(argv[i], flag) == 0)
                        return argv[i + 1];
        return NULL;
}

static uint16_t args_port(int argc, char **argv, uint16_t default_port) {
        const char *s = args_value(argc, argv, "--port");
        if (!s) return default_port;
        long v = strtol(s, NULL, 10);
        if (v <= 0 || v > 65535) {
                log_warn("invalid port '%s', using %u", s, default_port);
                return default_port;
        }
        return (uint16_t)v;
}

static void apply_log_flags(int argc, char **argv) {
        const char *level_str = args_value(argc, argv, "--log-level");

        if (level_str) {
                if      (strcmp(level_str, "error") == 0) log_set_level(LOG_LEVEL_ERROR);
                else if (strcmp(level_str, "warn")  == 0) log_set_level(LOG_LEVEL_WARN);
                else if (strcmp(level_str, "info")  == 0) log_set_level(LOG_LEVEL_INFO);
                else if (strcmp(level_str, "map")   == 0) log_set_level(LOG_LEVEL_MAP);
                else if (strcmp(level_str, "event") == 0) log_set_level(LOG_LEVEL_EVENT);
                else log_warn("unknown log level '%s'", level_str);
        }

        if (args_flag(argc, argv, "--no-color"))
                log_set_color(false);
}

static int run_local(const char *device_path, const char *config_path, bool grab) {
        const char *resolved = config_resolve_path(config_path);
        if (!resolved) {
                log_error("config not found: %s (also checked %s" KBX_CONFIG_DIR "/%s)",
                                config_path, getenv("HOME") ? getenv("HOME") : "~", config_path);
                return 1;
        }

        Config config = {0};

        if (!config_load(&config, resolved)) {
                log_error("failed to load config: %s", resolved);
                return 1;
        }

        Controller controller = {0};

        if (!controller_create(&controller,
                                config.name.data,
                                config.vendor,
                                config.product,
                                config.version))
        {
                log_error("failed to create controller");
                config_free(&config);
                return 1;
        }

        Input input = {0};

        if (!input_open(&input, device_path, grab)) {
                log_error("failed to open input device: %s", device_path);
                controller_destroy(&controller);
                config_free(&config);
                return 1;
        }

        Mapper mapper = {
                .config     = &config,
                .controller = &controller,
        };

        log_info("mode    : local");
        log_info("device  : %s", device_path);
        log_info("config  : %s", resolved);
        log_info("grab    : %s", grab ? "yes" : "no");
        log_info("ready");

        while (input_poll(&input, on_input_local, &mapper)) {}

        input_close(&input);
        controller_destroy(&controller);
        config_free(&config);

        return 0;
}

static int run_serve(const char *config_path, uint16_t port, int max_con) {
        const char *resolved = config_resolve_path(config_path);
        if (!resolved) {
                log_error("config not found: %s (also checked %s" KBX_CONFIG_DIR "/%s)",
                                config_path, getenv("HOME") ? getenv("HOME") : "~", config_path);
                return 1;
        }

        Config config = {0};

        if (!config_load(&config, resolved)) {
                log_error("failed to load config: %s", resolved);
                return 1;
        }

        Controller controller = {0};

        if (!controller_create(&controller,
                                config.name.data,
                                config.vendor,
                                config.product,
                                config.version))
        {
                log_error("failed to create controller");
                config_free(&config);
                return 1;
        }

        Net_Receiver receiver = {0};

        if (!net_receiver_open(&receiver, port)) {
                log_error("failed to bind UDP port %u", port);
                controller_destroy(&controller);
                config_free(&config);
                return 1;
        }

        Net_Client_Slot *slots = calloc(max_con, sizeof(*slots));

        if (!slots) {
                log_error("out of memory");
                net_receiver_close(&receiver);
                controller_destroy(&controller);
                config_free(&config);
                return 1;
        }

        Mapper mapper = {
                .config     = &config,
                .controller = &controller,
        };

        log_info("mode    : serve");
        log_info("config  : %s", resolved);
        log_info("port    : %u", port);
        log_info("max-con : %d", max_con);
        log_info("ready");

        for (;;) {
                Net_Packet        pkt = {0};
                struct sockaddr_in src = {0};

                if (!net_receiver_recv(&receiver, &pkt, &src))
                        break;

                if (pkt.type == (uint8_t)-1) {
                        log_warn("invalid packet from %s — dropped",
                                        net_addr_str(&src));
                        continue;
                }

                time_t now = time(NULL);

                int slot_idx = -1;

                for (int i = 0; i < max_con; ++i) {
                        if (!slots[i].occupied)
                                continue;

                        if (now - slots[i].last_seen > NET_CLIENT_TIMEOUT_SEC) {
                                log_info("client %s timed out",
                                                net_addr_str(&slots[i].addr));
                                slots[i].occupied = false;
                                continue;
                        }

                        if (slots[i].addr.sin_addr.s_addr == src.sin_addr.s_addr &&
                                        slots[i].addr.sin_port        == src.sin_port)
                        {
                                slot_idx = i;
                                break;
                        }
                }

                if (slot_idx < 0) {
                        for (int i = 0; i < max_con; ++i) {
                                if (!slots[i].occupied) {
                                        slot_idx = i;
                                        break;
                                }
                        }

                        if (slot_idx < 0) {
                                log_warn("max clients reached (%d), dropping %s",
                                                max_con, net_addr_str(&src));
                                continue;
                        }

                        slots[slot_idx].addr      = src;
                        slots[slot_idx].occupied  = true;
                        log_info("new client: %s (slot %d)",
                                        net_addr_str(&src), slot_idx);
                }

                slots[slot_idx].last_seen = now;

                if (pkt.type == NET_TYPE_BYE) {
                        log_info("client %s disconnected", net_addr_str(&src));
                        slots[slot_idx].occupied = false;
                        continue;
                }

                if (pkt.type == NET_TYPE_HELLO) {
                        log_info("hello from %s", net_addr_str(&src));
                        continue;
                }

                if (pkt.type == NET_TYPE_KEY) {
                        Input_Event event = {
                                .code  = pkt.code,
                                .value = pkt.value,
                        };

                        const char *in_code = libevdev_event_code_get_name(EV_KEY, event.code);

                        if (event.value != HOLDING) {
                                log_event("[%s] code=%s value=%d",
                                          net_addr_str(&src),
                                          in_code,
                                          event.value);
                        }

                        mapper_process(&mapper, &event);
                }
        }

        free(slots);
        net_receiver_close(&receiver);
        controller_destroy(&controller);
        config_free(&config);

        return 0;
}

static void on_input_send(const Input_Event *event, void *user_data) {

        Net_Sender *sender = user_data;

        const char *in_code = libevdev_event_code_get_name(EV_KEY, event->code);
        if (event->value != HOLDING) {
                log_event("code=%s value=%d", in_code, event->value);
        }

        net_sender_send(sender, NET_TYPE_KEY, event->code, event->value);
}

static int run_send(const char *device_path,
                const char *host,
                uint16_t    port,
                bool        grab)
{
        Net_Sender sender = {0};

        if (!net_sender_open(&sender, host, port)) {
                log_error("failed to resolve host: %s", host);
                return 1;
        }

        Input input = {0};

        if (!input_open(&input, device_path, grab)) {
                log_error("failed to open input device: %s", device_path);
                net_sender_close(&sender);
                return 1;
        }

        net_sender_send(&sender, NET_TYPE_HELLO, 0, 0);

        log_info("mode   : send");
        log_info("device : %s", device_path);
        log_info("server : %s:%u", host, port);
        log_info("grab   : %s", grab ? "yes" : "no");
        log_info("ready");

        while (input_poll(&input, on_input_send, &sender)) {}

        net_sender_send(&sender, NET_TYPE_BYE, 0, 0);

        input_close(&input);
        net_sender_close(&sender);

        return 0;
}

static void print_usage(const char *prog) {
        fprintf(stderr,
                        "usage:\n"
                        "  %s\n"
                        "      list keyboard devices\n\n"
                        "  %s edit <name>\n"
                        "      create/edit a config in ~/.local/share/kbx/configs/\n"
                        "      (uses $VISUAL / $EDITOR / vi)\n\n"
                        "  %s <device> <config> [--grab] [--log-level LEVEL] [--no-color]\n"
                        "      local mode: read keyboard, emit uinput controller\n\n"
                        "  %s serve <config> [--port N] [--max-con N] [--log-level LEVEL] [--no-color]\n"
                        "      server mode: receive UDP packets, emit uinput controller\n\n"
                        "  %s send <device> <host> [--port N] [--grab] [--log-level LEVEL] [--no-color]\n"
                        "      client mode: read keyboard, send UDP packets to server\n\n"
                        "config search order: current directory, then ~/.local/share/kbx/configs/\n"
                        "log levels: error | warn | info | map | event  (default: info)\n",
                        prog, prog, prog, prog, prog);
}

int main(int argc, char **argv) {
        if (argc < 2) {
                input_list_devices();
                return 0;
        }

        apply_log_flags(argc - 1, argv + 1);

        if (strcmp(argv[1], "edit") == 0) {
                if (argc < 3) {
                        print_usage(argv[0]);
                        return 1;
                }
                return run_edit(argv[2]);
        }

        if (strcmp(argv[1], "serve") == 0) {
                if (argc < 3) {
                        print_usage(argv[0]);
                        return 1;
                }

                const char *config_path = argv[2];
                uint16_t    port        = args_port(argc - 3, argv + 3, NET_DEFAULT_PORT);
                const char *max_str     = args_value(argc - 3, argv + 3, "--max-con");
                int         max_con     = max_str ? atoi(max_str) : 4;

                if (max_con <= 0) max_con = 4;

                return run_serve(config_path, port, max_con);
        }

        if (strcmp(argv[1], "send") == 0) {
                if (argc < 4) {
                        print_usage(argv[0]);
                        return 1;
                }

                const char *device_path = argv[2];
                const char *host        = argv[3];
                uint16_t    port        = args_port(argc - 4, argv + 4, NET_DEFAULT_PORT);
                bool        grab        = args_flag(argc - 4, argv + 4, "--grab");

                return run_send(device_path, host, port, grab);
        }

        if (argc >= 3) {
                const char *device_path = argv[1];
                const char *config_path = argv[2];
                bool        grab        = args_flag(argc - 3, argv + 3, "--grab");

                return run_local(device_path, config_path, grab);
        }

        print_usage(argv[0]);
        return 1;
}
