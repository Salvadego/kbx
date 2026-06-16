#ifndef CONTROLLER_H
#define CONTROLLER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
        int fd;

        uint16_t vendor;
        uint16_t product;
        uint16_t version;

        const char *name;
} Controller;

bool
controller_create(
        Controller *controller,
        const char *name,
        uint16_t vendor,
        uint16_t product,
        uint16_t version);

void
controller_destroy(
        Controller *controller);

bool
controller_button(
        Controller *controller,
        uint16_t button,
        int value);

bool
controller_axis(
        Controller *controller,
        uint16_t axis,
        int value);

bool
controller_sync(
        Controller *controller);

#endif /* CONTROLLER_H */

#ifdef CONTROLLER_IMPLEMENTATION

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static bool
controller_emit(
        Controller *controller,
        uint16_t type,
        uint16_t code,
        int32_t value)
{
        struct input_event ev = {0};

        ev.type  = type;
        ev.code  = code;
        ev.value = value;

        return write(
                controller->fd,
                &ev,
                sizeof(ev))
                == sizeof(ev);
}

bool
controller_button(
        Controller *controller,
        uint16_t button,
        int value)
{
        return controller_emit(
                controller,
                EV_KEY,
                button,
                value);
}

bool
controller_axis(
        Controller *controller,
        uint16_t axis,
        int value)
{
        return controller_emit(
                controller,
                EV_ABS,
                axis,
                value);
}

bool
controller_sync(
        Controller *controller)
{
        return controller_emit(
                controller,
                EV_SYN,
                SYN_REPORT,
                0);
}

bool
controller_create(
        Controller *controller,
        const char *name,
        uint16_t vendor,
        uint16_t product,
        uint16_t version)
{
        memset(controller, 0, sizeof(*controller));

        controller->fd =
                open(
                        "/dev/uinput",
                        O_WRONLY | O_NONBLOCK);

        if (controller->fd < 0)
                return false;

        controller->name    = name;
        controller->vendor  = vendor;
        controller->product = product;
        controller->version = version;

        ioctl(controller->fd,
              UI_SET_EVBIT,
              EV_KEY);

        ioctl(controller->fd,
              UI_SET_EVBIT,
              EV_ABS);

        /*
         * Buttons
         */
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_SOUTH);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_EAST);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_NORTH);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_WEST);

        ioctl(controller->fd, UI_SET_KEYBIT, BTN_TL);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_TR);

        ioctl(controller->fd, UI_SET_KEYBIT, BTN_SELECT);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_START);

        ioctl(controller->fd, UI_SET_KEYBIT, BTN_THUMBL);
        ioctl(controller->fd, UI_SET_KEYBIT, BTN_THUMBR);

        /*
         * Axes
         */
        ioctl(controller->fd, UI_SET_ABSBIT, ABS_X);
        ioctl(controller->fd, UI_SET_ABSBIT, ABS_Y);

        ioctl(controller->fd, UI_SET_ABSBIT, ABS_RX);
        ioctl(controller->fd, UI_SET_ABSBIT, ABS_RY);

        ioctl(controller->fd, UI_SET_ABSBIT, ABS_Z);
        ioctl(controller->fd, UI_SET_ABSBIT, ABS_RZ);

        ioctl(controller->fd, UI_SET_ABSBIT, ABS_HAT0X);
        ioctl(controller->fd, UI_SET_ABSBIT, ABS_HAT0Y);

        struct uinput_setup setup = {0};

        strncpy(
                setup.name,
                name,
                UINPUT_MAX_NAME_SIZE - 1);

        setup.id.bustype = BUS_USB;
        setup.id.vendor  = vendor;
        setup.id.product = product;
        setup.id.version = version;

        if (ioctl(
                        controller->fd,
                        UI_DEV_SETUP,
                        &setup) < 0)
        {
                close(controller->fd);
                return false;
        }

        struct uinput_abs_setup abs = {0};

        abs.absinfo.minimum = -32768;
        abs.absinfo.maximum = 32767;

        abs.code = ABS_X;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.code = ABS_Y;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.code = ABS_RX;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.code = ABS_RY;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.absinfo.minimum = 0;
        abs.absinfo.maximum = 255;

        abs.code = ABS_Z;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.code = ABS_RZ;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.absinfo.minimum = -1;
        abs.absinfo.maximum = 1;

        abs.code = ABS_HAT0X;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        abs.code = ABS_HAT0Y;
        ioctl(controller->fd,
              UI_ABS_SETUP,
              &abs);

        if (ioctl(
                        controller->fd,
                        UI_DEV_CREATE) < 0)
        {
                close(controller->fd);
                return false;
        }

        return true;
}

void
controller_destroy(
        Controller *controller)
{
        if (!controller)
                return;

        if (controller->fd >= 0) {
                ioctl(
                        controller->fd,
                        UI_DEV_DESTROY);

                close(controller->fd);
        }

        memset(controller, 0, sizeof(*controller));
}
#endif /* CONTROLLER_IMPLEMENTATION */
