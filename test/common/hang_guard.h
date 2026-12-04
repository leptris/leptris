/* test/common/hang_guard.h — hang-proof execution for specs that must
 * never be able to stall the suite.
 *
 * leptris#2281: the billion-laughs fixtures hung the parser forever.
 * A red-first spec for that cannot call leptris_parse_string inline —
 * on the broken engine the spec itself would hang. run_under_hang_guard
 * runs the probe in a forked child (POSIX) that arms alarm(timeout):
 * a hang dies as HG_TIMEOUT and the spec FAILS with "did not terminate
 * within N seconds" instead of taking the ctest run with it.
 *
 * The probe writes a fixed-size HangGuardReport through a pipe — the
 * status code, leptris_last_error()/position as seen IN THE CHILD
 * (thread-local slots do not survive a process boundary), and a
 * witness payload (length + FNV-1a digest + prefix of the text the
 * child read back) so the parent can assert on a full expansion
 * without shipping megabytes through the pipe.
 *
 * No fork (Windows): returns HG_NO_FORK and the spec GTEST_SKIPs — the
 * same _WIN32 gate the CLI specs use.
 *
 * The child must not use gtest macros (they would report from the
 * wrong process); it only fills the report. */
#ifndef LEPTRIS_TEST_HANG_GUARD_H
#define LEPTRIS_TEST_HANG_GUARD_H

#include <leptris.h>
#include <leptris/error.h>   /* leptris_last_error / _position */
#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#endif

namespace hang_guard {

enum Outcome {
    HG_COMPLETED = 0,  /* child ran the probe to completion (read the report) */
    HG_TIMEOUT,        /* watchdog killed it: the hang */
    HG_CRASH,          /* died by another signal */
    HG_NO_FORK         /* platform without fork: skip */
};

/* Fixed record — crosses the pipe by write/read of sizeof. */
struct Report {
    int probe_ok;            /* the probe's own verdict flag (1 = as expected) */
    int parsed;              /* 1 when the parse returned a document */
    int status;              /* LeptrisStatus from the parse */
    int line, column;        /* leptris_last_error_position in the child */
    char message[512];       /* leptris_last_error in the child */
    char witness[256];       /* prefix of the content the child read back */
    size_t witness_len;      /* FULL length of that content */
    uint64_t witness_hash;   /* FNV-1a 64 over the full content */
};

inline void report_init(Report* r) {
    std::memset(r, 0, sizeof(*r));
}

/* Digest a byte range into the report's witness (prefix + length + hash). */
inline void report_witness(Report* r, const char* data, size_t len) {
    if (!data) return;
    r->witness_len = len;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 1099511628211ull;
    }
    r->witness_hash = h;
    size_t n = len < sizeof(r->witness) - 1 ? len : sizeof(r->witness) - 1;
    std::memcpy(r->witness, data, n);
    r->witness[n] = '\0';
}

/* Record the child's thread-local error state into the report. */
inline void report_error(Report* r) {
    const char* msg = leptris_last_error();
    if (msg) {
        std::strncpy(r->message, msg, sizeof(r->message) - 1);
        r->message[sizeof(r->message) - 1] = '\0';
    }
    leptris_last_error_position(&r->line, &r->column);
}

#ifndef _WIN32

/* Parent side: poll the child for up to `timeout` seconds after its
 * own alarm should have fired; SIGKILL is the backstop for a child
 * that somehow ignored SIGALRM. */
inline Outcome wait_with_watchdog(pid_t pid, int timeout) {
    const long budget_ms = (long)timeout * 1000L + 3000L;
    long waited = 0;
    int status = 0;
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (WIFSIGNALED(status)) {
                return WTERMSIG(status) == SIGALRM ? HG_TIMEOUT : HG_CRASH;
            }
            return WEXITSTATUS(status) == 0 ? HG_COMPLETED : HG_CRASH;
        }
        if (r < 0) return HG_CRASH;
        if (waited >= budget_ms) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return HG_TIMEOUT;
        }
        struct timespec ts = {0, 20 * 1000 * 1000};  /* 20 ms */
        nanosleep(&ts, NULL);
        waited += 20;
    }
}

/* Run `probe` in a forked child under alarm(timeout). Returns the
 * outcome; `out` is valid for HG_COMPLETED. */
inline Outcome run(void (*probe)(Report*), Report* out, int timeout) {
    int fds[2];
    if (pipe(fds) != 0) return HG_CRASH;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return HG_CRASH;
    }
    if (pid == 0) {
        close(fds[0]);
        Report r;
        report_init(&r);
        alarm((unsigned)timeout);   /* default SIGALRM action: terminate */
        probe(&r);
        ssize_t w = write(fds[1], &r, sizeof(r));
        (void)w;
        close(fds[1]);
        _exit(0);
    }
    close(fds[1]);
    Outcome oc = wait_with_watchdog(pid, timeout);
    if (out) report_init(out);
    if (oc == HG_COMPLETED && out) {
        ssize_t got = read(fds[0], out, sizeof(*out));
        if (got != (ssize_t)sizeof(*out)) oc = HG_CRASH;
    }
    close(fds[0]);
    return oc;
}

#else

inline Outcome run(void (*probe)(Report*), Report* out, int) {
    (void)probe;
    (void)out;
    return HG_NO_FORK;
}

#endif

/* Read a fixture under LEPTRIS_FIXTURES_DIR/entity_limits. Empty on
 * a missing file (the caller ASSERTs). */
inline std::string fixture(const char* name) {
    std::string path = std::string(LEPTRIS_FIXTURES_DIR) + "/entity_limits/" + name;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string data;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    std::fclose(f);
    return data;
}

}  // namespace hang_guard

#endif /* LEPTRIS_TEST_HANG_GUARD_H */
