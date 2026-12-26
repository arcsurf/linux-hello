/*
 * pam_linux_hello: asks linux-hellod to recognise the user's face.
 *
 * Meant to be used as "auth sufficient": any problem simply falls through to
 * the password. It never runs for remote sessions.
 *
 * Options: quiet (no messages), timeout=SECONDS (upper bound, default 40).
 */
#define _GNU_SOURCE
#define PAM_SM_AUTH
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <security/pam_ext.h>
#include <security/pam_modules.h>

#ifndef LH_SOCKET
#define LH_SOCKET "/run/linux-hello/socket"
#endif

static int spanish(void) {
    const char *names[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (int i = 0; i < 3; i++) {
        const char *v = getenv(names[i]);
        if (v && *v) return strncmp(v, "es", 2) == 0;
    }
    return 0;
}
#define TR(en, es) (spanish() ? (es) : (en))

static int is_local_host(const char *h) {
    char me[256] = "";
    if (!h || !*h || !strcmp(h, "localhost") || !strcmp(h, "127.0.0.1") || !strcmp(h, "::1")) return 1;
    gethostname(me, sizeof me - 1);
    return !strcmp(h, me); /* sudo may set PAM_RHOST to the local host name */
}

/* sudo hides the caller's variables from getenv(), so look at the environment
 * the process was started with. */
static int started_over_ssh(void) {
    char *entry = NULL;
    size_t size = 0;
    int found = 0;
    FILE *f;
    if (getenv("SSH_CONNECTION") || getenv("SSH_TTY")) return 1;
    f = fopen("/proc/self/environ", "re");
    if (!f) return 0;
    while (!found && getdelim(&entry, &size, 0, f) > 0)
        found = !strncmp(entry, "SSH_CONNECTION=", 15) || !strncmp(entry, "SSH_TTY=", 8);
    free(entry);
    fclose(f);
    return found;
}

/* The audit session id is inherited and cannot be changed by the user, unlike
 * the SSH_* variables, so look the session up in logind. */
static int is_remote_session(void) {
    char id[32] = "", path[64], line[256];
    int remote = 0;
    FILE *f;
    if (started_over_ssh()) return 1;
    f = fopen("/proc/self/sessionid", "re");
    if (!f) return 0;
    if (!fgets(id, sizeof id, f)) id[0] = 0;
    fclose(f);
    if (!*id || strspn(id, "0123456789") != strlen(id) || !strcmp(id, "4294967295")) return 0;
    snprintf(path, sizeof path, "/run/systemd/sessions/%s", id);
    f = fopen(path, "re");
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "REMOTE=1", 8)) remote = 1;
    fclose(f);
    return remote;
}

static int connect_daemon(void) {
    struct sockaddr_un sa = {.sun_family = AF_UNIX};
    struct ucred peer;
    socklen_t len = sizeof peer;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    strncpy(sa.sun_path, LH_SOCKET, sizeof sa.sun_path - 1);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) ||
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) || peer.uid != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* Reads one line; returns 0 on timeout, EOF or overlong input. */
static int read_line(int fd, char *out, size_t size, long deadline) {
    size_t n = 0;
    while (n + 1 < size) {
        struct pollfd p = {fd, POLLIN, 0};
        long left = deadline - now_ms();
        ssize_t r;
        int k;
        if (left <= 0) return 0;
        k = poll(&p, 1, (int)left);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return 0;
        r = recv(fd, out + n, 1, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        if (out[n] == '\n') {
            out[n] = 0;
            return 1;
        }
        n++;
    }
    return 0;
}

int pam_sm_authenticate(pam_handle_t *pamh, int flags, int argc, const char **argv) {
    const char *user = NULL;
    const void *rhost = NULL;
    int quiet = (flags & PAM_SILENT) != 0, seconds = 40, fd, n, told = 0, result = PAM_AUTHINFO_UNAVAIL;
    char line[512];
    long deadline;

    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "quiet")) quiet = 1;
        else if (!strncmp(argv[i], "timeout=", 8)) seconds = atoi(argv[i] + 8);
        else pam_syslog(pamh, LOG_WARNING, "unknown option: %s", argv[i]);
    }
    if (seconds < 1 || seconds > 120) seconds = 40;

    if (pam_get_item(pamh, PAM_RHOST, &rhost) == PAM_SUCCESS && !is_local_host(rhost)) return PAM_AUTHINFO_UNAVAIL;
    if (is_remote_session()) return PAM_AUTHINFO_UNAVAIL;
    if (pam_get_user(pamh, &user, NULL) != PAM_SUCCESS || !user || !*user || strpbrk(user, " \t\r\n"))
        return PAM_USER_UNKNOWN;

    fd = connect_daemon();
    if (fd < 0) {
        pam_syslog(pamh, LOG_NOTICE, "linux-hellod is not available");
        return PAM_AUTHINFO_UNAVAIL;
    }
    n = snprintf(line, sizeof line, "AUTH %s\n", user);
    if (n < 0 || (size_t)n >= sizeof line || send(fd, line, (size_t)n, MSG_NOSIGNAL) != n) {
        close(fd);
        return PAM_AUTHINFO_UNAVAIL;
    }
    deadline = now_ms() + seconds * 1000L;
    while (read_line(fd, line, sizeof line, deadline)) {
        if (!strcmp(line, "OK")) {
            pam_syslog(pamh, LOG_NOTICE, "face recognised for user %s", user);
            result = PAM_SUCCESS;
            break;
        }
        if (!strncmp(line, "ERR ", 4)) {
            const char *why = line + 4;
            if (!strcmp(why, "not-recognized") || !strcmp(why, "no-face")) result = PAM_AUTH_ERR;
            if (strcmp(why, "not-enrolled")) pam_syslog(pamh, LOG_NOTICE, "no face login for %s: %s", user, why);
            if (!quiet && !strcmp(why, "not-recognized")) pam_info(pamh, "%s", TR("Face not recognised", "Cara no reconocida"));
            break;
        }
        if (!quiet && !told && !strcmp(line, "INFO scanning")) {
            pam_info(pamh, "%s", TR("Looking for you…", "Buscando tu cara…"));
            told = 1;
        }
    }
    close(fd);
    return result;
}

int pam_sm_setcred(pam_handle_t *pamh, int flags, int argc, const char **argv) {
    (void)pamh, (void)flags, (void)argc, (void)argv;
    return PAM_SUCCESS;
}
