/*
 * powkiddy_daemon.c
 * Unified daemon for Powkiddy X39 Pro:
 *   - ADB hotplug (USB PC+Charger detection)
 *   - Earphone detection (via /sys/kernel/debug/gpio)
 *   - Power button long press shutdown
 *   - Speaker PA control when a process of SOUND_PROCESS_LIST runs
 *   - VOL+/VOL- handling (tinymix) when a process of SET_VOLUME_PROCESS_LIST runs
 *
 * Build:
 *   arm-buildroot-linux-uclibcgnueabi-gcc -O2 -o powkiddy_daemon powkiddy_daemon.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <sys/reboot.h>
#include <linux/input.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <dirent.h>
#include <ctype.h>
/* ─── Configuration ─────────────────────────────────────────────────────── */

#define POLL_INTERVAL_MS        500

/* USB monitor sysfs paths */
#define USB_PC_CONNECTED        "/sys/monitor/usb_port/status/pc_connected"
#define USB_CHARGER_CONNECTED   "/sys/monitor/usb_port/status/charger_connected"
#define USB_PORT_TYPE           "/sys/monitor/usb_port/config/port_type"
#define USB_RUN                 "/sys/monitor/usb_port/config/run"

/* GPIO debug for earphone */
#define GPIO_DEBUG              "/sys/kernel/debug/gpio"
#define GPIO_EARPHONE_NAME      "earphone_detect_gpio"

/* USB gadget control via native usb.sh */
#define USB_SH                  "/usr/bin/usb.sh"

/* Tinymix PA controls */
#define TINYMIX_PATH            "tinymix"
#define PA_SWITCH_CTL           "35"    /* speaker on off switch */
#define ACTIVATE_SOUND          "SOUND_PROCESS_LIST"
#define SET_SOUND               "SET_VOLUME_PROCESS_LIST"
#define FULL_VOLUME             "FULL_VOLUME_PROCESS_LIST"  /* hw volume -> VOLUME_MAX when one starts */
#define PROCESS_LIST_SEP        ":;,"   /* accepted separators in *_PROCESS_LIST */

/* Volume control */
#define VOLUME_CTL              15      /* tinymix control id for volume */
#define VOLUME_MIN              0
#define VOLUME_MAX              40
#define VOLUME_STEP             1
#define VOLUME_DEFAULT          20
#define REPEAT_INITIAL_DELAY_MS 500
#define REPEAT_RATE_MS          100
/* Power button */
#define INPUT_EVENT0            "/dev/input/event0"
#define INPUT_EVENT1            "/dev/input/event1"
#define EVDEV_BTN_POWER         116
#define EVDEV_BTN_VOLUP         115
#define EVDEV_BTN_VOLDOWN       114
#define POWER_HOLD_MS           1500

/* Log */
#define LOG_PATH                "/tmp/powkiddy_daemon.log"

/* ─── Globals ────────────────────────────────────────────────────────────── */

static FILE        *log_fp       = NULL;
static volatile int running      = 1;
static int          adb_active   = 0;

/* Power button state */
static int          power_pressed     = 0;
static long long    power_press_time  = 0;
static int          power_triggered   = 0;

/* Volume state */
static int          volume_enabled     = 0;   /* refreshed every POLL_INTERVAL_MS */
static int          current_volume     = -1;
static int          volup_pressed      = 0;
static int          voldown_pressed    = 0;
static long long    vol_press_time     = 0;
static long long    last_repeat_time   = 0;

/* ─── Time ───────────────────────────────────────────────────────────────── */

static long long get_time_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

/* ─── Logging ────────────────────────────────────────────────────────────── */

static void log_msg(const char *fmt, ...)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char timebuf[32];
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", tm);

    va_list ap;
    va_start(ap, fmt);
    fprintf(log_fp, "[%s] ", timebuf);
    vfprintf(log_fp, fmt, ap);
    fprintf(log_fp, "\n");
    fflush(log_fp);
    va_end(ap);
}

/* ─── File helpers ───────────────────────────────────────────────────────── */

static int read_file_str(const char *path, char *buf, size_t len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, len - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    if (nl) *nl = '\0';
    return 0;
}

static int write_file_str(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    write(fd, val, strlen(val));
    close(fd);
    return 0;
}

static int read_file_int(const char *path)
{
    char buf[16];
    if (read_file_str(path, buf, sizeof(buf)) < 0) return -1;
    return atoi(buf);
}

static int run_cmd(const char *cmd)
{
    log_msg("CMD: %s", cmd);
    int ret = system(cmd);
    if (ret != 0) log_msg("CMD failed: %d", ret);
    return ret;
}

/* ─── Earphone detection ─────────────────────────────────────────────────── */

/*
 * Parse /sys/kernel/debug/gpio for earphone_detect_gpio
 * Returns 1 if plugged (lo), 0 if unplugged (hi), -1 on error
 */
static int read_earphone_state(void)
{
    FILE *f = fopen(GPIO_DEBUG, "r");
    if (!f) return -1;

    char line[128];
    int result = -1;

    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, GPIO_EARPHONE_NAME)) {
            if (strstr(line, " lo"))
                result = 1;  /* lo = plugged */
            else if (strstr(line, " hi"))
                result = 0;  /* hi = unplugged */
            break;
        }
    }

    fclose(f);
    return result;
}

static void set_pa(int on)
{
    if (on) {
        log_msg("Earphone unplugged -> PA on");
        run_cmd(TINYMIX_PATH " " PA_SWITCH_CTL " 1");
    } else {
        log_msg("Earphone plugged -> PA off");
        run_cmd(TINYMIX_PATH " " PA_SWITCH_CTL " 0");
    }
}

static int process_exists(const char *name)
{
    DIR *proc = opendir("/proc");
    if (!proc)
        return 0;

    struct dirent *ent;

    while ((ent = readdir(proc)) != NULL)
    {
        /*
         * PID directories only
         */

        if (!isdigit(ent->d_name[0]))
            continue;

        char path[256];
        snprintf(path, sizeof(path),
                 "/proc/%s/comm",
                 ent->d_name);

        FILE *f = fopen(path, "r");
        if (!f)
            continue;

        char comm[256];

        if (fgets(comm, sizeof(comm), f))
        {
            /*
             * remove trailing newline
             */

            comm[strcspn(comm, "\n")] = 0;

            if (strcmp(comm, name) == 0)
            {
                fclose(f);
                closedir(proc);
                return 1;
            }
        }

        fclose(f);
    }

    closedir(proc);

    return 0;
}

/*
 * Returns 1 if a process listed in env var `env_name` (separated by ':' ';' or ',')
 * is running, 0 otherwise.
 * If the env var is not set / empty, returns `default_if_unset`.
 */
static int any_process_running(const char *env_name, int default_if_unset)
{
    const char *env = getenv(env_name);
    if (!env || !*env)
        return default_if_unset;

    /* strtok modifies buffer */
    char *copy = strdup(env);
    if (!copy)
        return 0;

    int found = 0;
    char *tok = strtok(copy, PROCESS_LIST_SEP);

    while (tok)
    {
        if (*tok && process_exists(tok))
        {
            found = 1;
            break;
        }
        tok = strtok(NULL, PROCESS_LIST_SEP);
    }

    free(copy);
    return found;
}

/* ─── Volume ─────────────────────────────────────────────────────────────── */

static int get_volume(void)
{
    char cmd[64];
    char output[256];
    int volume = -1;

    snprintf(cmd, sizeof(cmd), TINYMIX_PATH " %d 2>/dev/null", VOLUME_CTL);

    FILE *fp = popen(cmd, "r");
    if (!fp)
        return -1;

    if (fgets(output, sizeof(output), fp))
    {
        char *value = strchr(output, ':');
        volume = atoi(value ? value + 1 : output);
    }

    pclose(fp);
    return volume;
}

static void set_volume(int volume)
{
    char cmd[64];

    if (volume < VOLUME_MIN) volume = VOLUME_MIN;
    if (volume > VOLUME_MAX) volume = VOLUME_MAX;
    if (volume == current_volume) return;   /* already at min/max */

    snprintf(cmd, sizeof(cmd), TINYMIX_PATH " %d %d >/dev/null 2>&1",
             VOLUME_CTL, volume);

    if (system(cmd) == 0)
    {
        current_volume = volume;
        log_msg("Volume set to %d/%d", volume, VOLUME_MAX);
    }
    else
        log_msg("Volume set failed (%d)", volume);
}

static void adjust_volume(int delta)
{
    if (current_volume < 0)
    {
        current_volume = get_volume();
        if (current_volume < 0)
            current_volume = VOLUME_DEFAULT;
    }
    set_volume(current_volume + delta);
}

/* ─── ADB management ─────────────────────────────────────────────────────── */
/*
static void adb_cleanup(void)
{
    log_msg("ADB cleanup...");
    run_cmd(USB_SH " DISABLE 2>/dev/null");
    sleep_ms(1000);
    run_cmd(USB_SH " ENABLE_HOST 2>/dev/null");
    sleep_ms(1000);
}

static int adb_load(void)
{
    log_msg("ADB loading...");

    run_cmd(USB_SH " DISABLE_HOST 2>/dev/null");
    sleep_ms(1000);

    if (run_cmd(USB_SH " ADD_FUNCTIONS mass_adb 2>/dev/null") != 0) {
        log_msg("usb.sh ADD_FUNCTIONS failed");
        return -1;
    }
*/
    /* Wait for gadget + adbd to fully initialize.
     * USB status fluctuates during this period - main loop must ignore it. */
/*    sleep_ms(4000);

    char state[32] = "";
    read_file_str("/sys/class/android_usb/android0/state", state, sizeof(state));
    log_msg("ADB gadget state: %s", state);

    adb_active = 1;
    return 0;
}
*/
/* ─── Power button ───────────────────────────────────────────────────────── */
static void trigger_poweroff(void)
{

    log_msg("Power button held %dms -> shutdown", POWER_HOLD_MS);
    system("shutdown.sh");
    running = 0;
}

static void handle_key_event(struct input_event *ev)
{
    if (ev->type != EV_KEY) return;

    /* ev->value == 2 (kernel autorepeat) ignored: repeat handled in main loop */
    if (ev->code == EVDEV_BTN_VOLUP || ev->code == EVDEV_BTN_VOLDOWN) {
        int up = (ev->code == EVDEV_BTN_VOLUP);

        if (ev->value == 1) {
            if (!volume_enabled)
                return;
            /* volume may have been changed by another program: resync */
            current_volume = get_volume();
            adjust_volume(up ? VOLUME_STEP : -VOLUME_STEP);
            volup_pressed    = up;
            voldown_pressed  = !up;
            vol_press_time   = get_time_ms();
            last_repeat_time = vol_press_time;
        } else if (ev->value == 0) {
            if (up) volup_pressed = 0;
            else    voldown_pressed = 0;
        }
        return;
    }

    if (ev->code == EVDEV_BTN_POWER) {
        if (ev->value == 1) {
            power_pressed    = 1;
            power_press_time = get_time_ms();
            power_triggered  = 0;
            log_msg("Power button pressed");
        } else if (ev->value == 0) {
            power_pressed   = 0;
            power_triggered = 0;
            log_msg("Power button released");
        }
    }
}

static int open_input(const char *dev)
{
    int fd = open(dev, O_RDONLY | O_NONBLOCK);
    if (fd >= 0)
        log_msg("Opened input: %s", dev);
    else
        log_msg("Failed to open input: %s (%s)", dev, strerror(errno));
    return fd;
}

/* ─── Signal handler ─────────────────────────────────────────────────────── */

static void sig_handler(int sig)
{
    (void)sig;
    running = 0;
}

/* ─── Main ───────────────────────────────────────────────────────────────── */

int main(void)
{
    log_fp = fopen(LOG_PATH, "w");
    if (!log_fp) log_fp = stderr;

    log_msg("powkiddy_daemon started");

    signal(SIGTERM, sig_handler);
    signal(SIGINT,  sig_handler);
    signal(SIGCHLD, SIG_DFL);  /* Avoid zombie children from system() */

    /* Init USB monitor in device mode */
//    write_file_str(USB_PORT_TYPE, "0");
//    write_file_str(USB_RUN,       "1");

    /* Open input devices for power button */
    int event0_fd = open_input(INPUT_EVENT0);
    int event1_fd = open_input(INPUT_EVENT1);

    int prev_pc       = -1;
    int prev_earphone = -1;
    int prev_loudspeaker = 0; //loudspeaker is off at starting
    long long last_poll = 0;
    int prev_full_volume = 0;
    set_pa(0);

    while (running) {

        /* ── Input event polling (non-blocking) ── */
        if (event0_fd >= 0 || event1_fd >= 0) {
            fd_set readfds;
            struct timeval tv;
            FD_ZERO(&readfds);
            int max_fd = -1;

            if (event0_fd >= 0) { FD_SET(event0_fd, &readfds); if (event0_fd > max_fd) max_fd = event0_fd; }
            if (event1_fd >= 0) { FD_SET(event1_fd, &readfds); if (event1_fd > max_fd) max_fd = event1_fd; }

            tv.tv_sec  = 0;
            tv.tv_usec = 50000;  /* 50ms */

            int sret = select(max_fd + 1, &readfds, NULL, NULL, &tv);
            if (sret < 0 && errno != EINTR)
                sleep_ms(50);
            if (sret > 0) {
                struct input_event ev;
                if (event0_fd >= 0 && FD_ISSET(event0_fd, &readfds))
                    while (read(event0_fd, &ev, sizeof(ev)) == sizeof(ev))
                        handle_key_event(&ev);
                if (event1_fd >= 0 && FD_ISSET(event1_fd, &readfds))
                    while (read(event1_fd, &ev, sizeof(ev)) == sizeof(ev))
                        handle_key_event(&ev);
            }
        }

        long long now = get_time_ms();

        /* ── Volume repeat while VOL+/VOL- held ── */
        if (volume_enabled && (volup_pressed || voldown_pressed) &&
            (now - vol_press_time)   >= REPEAT_INITIAL_DELAY_MS &&
            (now - last_repeat_time) >= REPEAT_RATE_MS)
        {
            adjust_volume(volup_pressed ? VOLUME_STEP : -VOLUME_STEP);
            last_repeat_time = now;
        }

        /* ── Power button hold check ── */
        if (power_pressed && !power_triggered) {
            if ((now - power_press_time) >= POWER_HOLD_MS) {
                power_triggered = 1;
                trigger_poweroff();
            }
        }
        
        /* Slow checks (/proc scan, gpio) only every POLL_INTERVAL_MS,
         * the loop itself runs at select() rate (50ms) for key responsiveness */
        if ((now - last_poll) < POLL_INTERVAL_MS)
            continue;
        last_poll = now;

        //check if volume keys must be handled
        int vol_found = any_process_running(SET_SOUND, 0);
        if (vol_found != volume_enabled) {
            log_msg("Volume keys handling %s", vol_found ? "enabled" : "disabled");
            volume_enabled = vol_found;
            if (!volume_enabled)
                volup_pressed = voldown_pressed = 0;
            current_volume = -1;  /* force resync on next press */
        }

        //processes handling their own volume: put hw mixer at max when one starts
        int full_volume = any_process_running(FULL_VOLUME, 0);
        if (full_volume && !prev_full_volume) {
            log_msg("FULL_VOLUME_PROCESS_LIST process started -> volume %d", VOLUME_MAX);
            current_volume = get_volume();
            set_volume(VOLUME_MAX);
        }
        prev_full_volume = full_volume;

        //check if sound output must be set to on
        int process_found = any_process_running(ACTIVATE_SOUND, 1);
        if(process_found == 0) // no process found
        {
            if(prev_loudspeaker == 1)//loudspeaker set to on, we set to off
            {
                set_pa(0);  /* loudspeaker set to off */
                prev_loudspeaker = 0;
            }
        }
        else
        {
            int earphone = read_earphone_state();
            if (earphone == 1 && prev_loudspeaker == 1)  //headset connected and loudspeakder connected
            {
                set_pa(0);  /* loudspeaker set to off */
                prev_loudspeaker = 0;
            }
            else if(earphone == 0 && prev_loudspeaker == 0) //headset disconnected and loudspeaker off, set to on
            { //set pa to on
                set_pa(1);  /* loudspeaker set to on */
                prev_loudspeaker = 1;
            }
        }

        /* ── ADB hotplug ── */
/*        int pc      = read_file_int(USB_PC_CONNECTED);
        int charger = read_file_int(USB_CHARGER_CONNECTED);

        if (pc == 1 && charger != 0 && prev_pc != 1) {
            log_msg("USB PC+Charger detected"); */
            /* Record connect time for debounce */
/*            long long connect_time = get_time_ms();
            if (adb_load() < 0) {
                log_msg("ADB init failed, will retry on next plug");
                prev_pc = 0;
            } else {
                prev_pc = 1;
                (void)connect_time;
            }
        } else if (pc == 0 && charger == 0 && prev_pc == 1) {
	*/
            /* Only disconnect if BOTH pc and charger are 0
             * and we wait for a stable low reading */
  /*          sleep_ms(1000);
            int pc2      = read_file_int(USB_PC_CONNECTED);
            int charger2 = read_file_int(USB_CHARGER_CONNECTED);
            if (pc2 == 0 && charger2 == 0) {
                log_msg("USB disconnected (confirmed)");
                adb_cleanup();
                adb_active = 0;
                prev_pc = 0;
            } else {
                log_msg("USB disconnect was transient, ignoring");
            }
        } else if (pc >= 0 && prev_pc == -1) {
	*/
            /* First read - init state without triggering */
   //         prev_pc = (pc == 1 && charger != 0) ? 1 : 0;
     //   }

    }

    /* Cleanup on exit */
    log_msg("Daemon exiting...");
//    if (adb_active) adb_cleanup();
    if (event0_fd >= 0) close(event0_fd);
    if (event1_fd >= 0) close(event1_fd);
    if (log_fp != stderr) fclose(log_fp);

    return 0;
}