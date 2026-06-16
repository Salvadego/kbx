#ifndef INPUT_H
#define INPUT_H

#include <stdbool.h>
#include <stdint.h>

#define HOLDING 2
#define PRESSED 1
#define GRAB    1
#define UNGRAB  0

typedef struct {
        uint16_t code;
        int32_t  value;
} Input_Event;

typedef void (*Input_Callback)(const Input_Event *event, void *user_data);

typedef struct {
        void *backend;
        bool ctrl_hold;
        bool grabbing;
} Input;

bool input_open(Input *input, const char *device_path, bool grab);

void input_close(Input *input);

bool input_poll(Input *input, Input_Callback callback, void *user_data);

void input_list_devices(void);

#endif /* INPUT_H */

#ifdef INPUT_IMPLEMENTATION

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

typedef struct {
        int fd;
} Input_Backend;

static bool test_key_bit(const unsigned long *bits, unsigned int key) {
        return bits[key / (8 * sizeof(unsigned long))] &
                (1UL << (key % (8 * sizeof(unsigned long))));
}

static bool device_is_keyboard(int fd) {
        unsigned long key_bits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1];

        memset(key_bits, 0, sizeof(key_bits));

        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) {
                return false;
        }

        static const unsigned int keys[] = {
                KEY_A, KEY_Z, KEY_SPACE, KEY_ENTER, KEY_ESC, KEY_LEFTSHIFT,
        };

        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
                if (!test_key_bit(key_bits, keys[i])) {
                        return false;
                }
        }

        return true;
}

static bool device_is_grabbed(const char *path) {
        int fd = open(path, O_RDONLY);

        if (fd < 0)
                return false;

        int grabbed = ioctl(fd, EVIOCGRAB, (void *)GRAB);

        if (grabbed < 0) {
                close(fd);
                return true;
        }

        ioctl(fd, EVIOCGRAB, (void *)UNGRAB);

        close(fd);

        return false;
}

static void print_processes_using_device(const char *path) {
        DIR *proc = opendir("/proc");

        if (!proc)
                return;

        struct dirent *pid_ent;

        while ((pid_ent = readdir(proc))) {
                if (!isdigit((unsigned char)pid_ent->d_name[0]))
                        continue;

                char fd_dir[PATH_MAX];

                int n = snprintf(fd_dir, sizeof(fd_dir), "/proc/%s/fd", pid_ent->d_name);

                if (n < 0 || (size_t)n >= sizeof(fd_dir))
                        continue;

                DIR *fds = opendir(fd_dir);

                if (!fds)
                        continue;

                struct dirent *fd_ent;

                while ((fd_ent = readdir(fds))) {
                        if (fd_ent->d_name[0] == '.')
                                continue;

                        char link_path[PATH_MAX];
                        char target[PATH_MAX];

                        n = snprintf(link_path, sizeof(link_path), "%s/%s", fd_dir,
                                     fd_ent->d_name);

                        if (n < 0 || (size_t)n >= sizeof(link_path))
                                continue;

                        ssize_t len = readlink(link_path, target, sizeof(target) - 1);

                        if (len < 0)
                                continue;

                        target[len] = '\0';

                        if (strcmp(target, path) != 0)
                                continue;

                        char comm_path[PATH_MAX];

                        n = snprintf(comm_path, sizeof(comm_path), "/proc/%s/comm",
                                     pid_ent->d_name);

                        if (n < 0 || (size_t)n >= sizeof(comm_path))
                                continue;

                        FILE *fp = fopen(comm_path, "r");

                        if (!fp)
                                continue;

                        char comm[256];

                        if (fgets(comm, sizeof(comm), fp)) {
                                comm[strcspn(comm, "\n")] = '\0';

                                printf("PID %-8s %s\n", pid_ent->d_name, comm);
                        }

                        fclose(fp);
                }

                closedir(fds);
        }

        closedir(proc);
}

bool input_open(Input *input, const char *device_path, bool grab) {
        memset(input, 0, sizeof(*input));

        if (device_is_grabbed(device_path)) {
                fprintf(stderr, "%s is grabbed\n", device_path);

                print_processes_using_device(device_path);

                return false;
        }

        Input_Backend *backend = calloc(1, sizeof(*backend));

        if (!backend)
                return false;

        backend->fd = open(device_path, O_RDONLY);

        if (backend->fd < 0) {
                free(backend);
                return false;
        }

        if (!device_is_keyboard(backend->fd)) {
                fprintf(stderr, "%s is not a keyboard\n", device_path);

                close(backend->fd);
                free(backend);

                return false;
        }

        if (grab) {
                log_info("Use CTRL+F1 to toggle grab in your keyboard\n");
                input->grabbing = true;
                if (ioctl(backend->fd, EVIOCGRAB, (void *)GRAB) < 0) {
                        log_warn("failed to grab device: %s", strerror(errno));
                }
        }
        input->backend = backend;

        return true;
}

void input_grab_toggle(Input *input) {
        Input_Backend *backend = input->backend;
        if (!backend)
                return;

        // 1 = Exclusive grab (intercepts all events from OS)
        // 0 = Release grab (OS handles events normally again)
        input->grabbing = !input->grabbing;
        unsigned long grab_state = input->grabbing ? 1 : 0;

        if (ioctl(backend->fd, EVIOCGRAB, (void *)grab_state) < 0) {
                perror("EVIOCGRAB failed");
        }
}


void input_close(Input *input) {
        Input_Backend *backend = input->backend;

        if (!backend)
                return;

        ioctl(backend->fd, EVIOCGRAB, (void *)UNGRAB);
        close(backend->fd);

        free(backend);
        input->backend = NULL;
}

bool input_poll(Input *input, Input_Callback callback, void *user_data) {
        Input_Backend *backend = input->backend;

        struct pollfd pfd = {
                .fd = backend->fd,
                .events = POLLIN,
        };

        if (poll(&pfd, 1, -1) <= 0)
                return false;

        struct input_event ev;

        while (read(backend->fd, &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type != EV_KEY)
                        continue;

                if (ev.code == KEY_LEFTCTRL) {
                        if (ev.value == PRESSED || ev.value == HOLDING) {
                                input->ctrl_hold = 1;
                        } else {
                                input->ctrl_hold = 0;
                        }
                }

                if (input->ctrl_hold) {
                        if (ev.code == KEY_F1 && ev.value == 1) {
                                input_grab_toggle(input);
                        }
                        if (ev.code == KEY_ESC && ev.value == 1) {
                                exit(0);
                        }
                }


                Input_Event input_ev = {
                        .code = ev.code,
                        .value = ev.value,
                };

                // printf("INPUT code=%u value=%d\n", input_ev.code, input_ev.value);

                callback(&input_ev, user_data);
        }

        return true;
}

void input_list_devices(void) {
        glob_t globbuf = {0};

        if (glob("/dev/input/event*", 0, NULL, &globbuf) != 0) {
                return;
        }

        for (size_t i = 0; i < globbuf.gl_pathc; ++i) {
                const char *path = globbuf.gl_pathv[i];

                int fd = open(path, O_RDONLY);

                if (fd < 0)
                        continue;

                if (!device_is_keyboard(fd)) {
                        close(fd);
                        continue;
                }

                char name[256] = {0};

                ioctl(fd, EVIOCGNAME(sizeof(name)), name);

                printf("%-20s %s", path, name);

                if (device_is_grabbed(path))
                        printf(" [GRABBED]");

                putchar('\n');

                close(fd);
        }

        globfree(&globbuf);
}

#endif /* INPUT_IMPLEMENTATION */
