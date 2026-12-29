/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GTA VI Save Names: rename your GTA VI saves from a web page, on a jailbroken PS5.
 *
 * GTA VI's Load menu gets its list from the PS5's own list of saves (savedata.db). Each row has a name (sub_title) and a
 * number (user_param) for the mission and the percentage. With a number, the menu shows the mission and ignores the name.
 * Without one (0), it shows the name. So this writes your name and the number 0 there, and keeps the game's own two values
 * to put back later. The saves themselves are never opened or changed.
 *
 * That the menu reads savedata.db was found by kerrdec97 (gta6-save-transfer); how to see the running game comes from
 * Garlic SaveMgr by earthonion.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "sqlite3.h"

#ifndef VERSION
#define VERSION "1.0.0"
#endif
#define PORT 8097
#define NAME_MAX_CHARS 40
#define NAME_MAX_BYTES 127              /* the game's field holds 128 */
#define BACKUPS_KEPT 20

#ifdef TEST                             /* the test build runs on a PC, in a folder that looks like the PS5 */
static const char *root(void) { const char *r = getenv("TEST_ROOT"); return r ? r : "/nowhere"; }
static int running_app(char *id, size_t cap) {
    char path[512]; snprintf(path, sizeof path, "%s/running", root());
    FILE *f = fopen(path, "r"); id[0] = 0;
    if (!f) return 0;
    if (!fgets(id, (int)cap, f)) id[0] = 0;
    fclose(f); return 1;
}
static void notify(const char *text) { printf("NOTIFY %s\n", text); fflush(stdout); }
static void privileges(void) {}
#else
#include <sys/syscall.h>
#include <ps5/kernel.h>
int sceUserServiceInitialize(void *);
int sceSystemServiceGetAppIdOfRunningBigApp(void);
int sceLncUtilGetAppTitleId(unsigned int, char *);
typedef struct { char unused[45]; char message[3075]; } notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
static const char *root(void) { return ""; }
/* 1 when a game is open; its id, or "" when the PS5 doesn't say */
static int running_app(char *id, size_t cap) {
    char tid[32] = {0};
    int app = sceSystemServiceGetAppIdOfRunningBigApp();
    id[0] = 0;
    if (app <= 0) return 0;
    sceLncUtilGetAppTitleId((unsigned)app, tid);
    snprintf(id, cap, "%s", tid);
    return 1;
}
static void notify(const char *text) {
    notify_request_t r; memset(&r, 0, sizeof r);
    snprintf(r.message, sizeof r.message, "%s", text);
    sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
}
static void privileges(void) {
    pid_t pid = getpid(); uint8_t caps[16];
    syscall(SYS_thr_set_name, -1, "gta6-save-names.elf");
    sceUserServiceInitialize(0);
    kernel_set_ucred_authid(pid, 0x4800000000000010ULL);
    if (kernel_get_ucred_caps(pid, caps) == 0) { caps[7] |= 0x40; kernel_set_ucred_caps(pid, caps); }
    setuid(0);
}
#endif

__asm__(".section .rodata\n.global page_start\npage_start:\n.incbin \"" PAGE "\"\n.global page_end\npage_end:\n.byte 0\n.text\n");
extern const char page_start[], page_end[];

static const struct { const char *id, *region; } GAMES[] = {
    {"PPSA38500", "Australia / New Zealand"}, {"PPSA01547", "US / Europe"}, {"PPSA29660", "Japan"}};
#define NGAMES (sizeof GAMES / sizeof GAMES[0])
#define SELECT_ROW "SELECT sub_title, user_param, mtime FROM savedata WHERE title_id=?1 AND dir_name=?2"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;    /* one request at a time: SQLite is built without threads */
static volatile int stopping;

/* ---------------------------------------------------------------- text that grows */

typedef struct { char *at; size_t len, cap; } text_t;

static void add_raw(text_t *t, const char *s, size_t n) {
    if (t->len + n + 1 > t->cap) {
        size_t cap = (t->len + n + 1) * 2;
        char *p = realloc(t->at, cap);
        if (!p) return;
        t->at = p; t->cap = cap;
    }
    memcpy(t->at + t->len, s, n);
    t->at[t->len += n] = 0;
}

static void add(text_t *t, const char *format, ...) {
    char s[1024]; va_list a;
    va_start(a, format); int n = vsnprintf(s, sizeof s, format, a); va_end(a);
    if (n > 0) add_raw(t, s, (size_t)n < sizeof s ? (size_t)n : sizeof s - 1);
}

static void add_string(text_t *t, const char *s) {           /* as JSON */
    add_raw(t, "\"", 1);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { add_raw(t, "\\", 1); add_raw(t, s, 1); }
        else if (c < 0x20) add(t, "\\u%04x", c);
        else add_raw(t, s, 1);
    }
    add_raw(t, "\"", 1);
}

/* ---------------------------------------------------------------- the two databases */

static void data_path(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/data/gta6-save-names%s%s", root(), *name ? "/" : "", name);
}

static void list_path(char *out, size_t cap, const char *uid) {
    snprintf(out, cap, "%s/system_data/savedata_prospero/%s/db/user/savedata.db", root(), uid);
}

static sqlite3 *open_db(const char *path, int flags, char *error, size_t cap) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, flags, NULL) != SQLITE_OK) {
        snprintf(error, cap, "Could not open %s: %s", path, db ? sqlite3_errmsg(db) : "no memory");
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 5000);
    return db;
}

/* what the game itself wrote for the saves renamed here */
static sqlite3 *open_own(char *error, size_t cap) {
    char path[512];
    data_path(path, sizeof path, "names.db");
    sqlite3 *db = open_db(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, error, cap);
    if (db && sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS names (uid TEXT, title TEXT, dir TEXT, name TEXT, game_name TEXT,"
                               "game_number INTEGER, date TEXT, PRIMARY KEY (uid, title, dir))", NULL, NULL, NULL) != SQLITE_OK) {
        snprintf(error, cap, "Could not use %s: %s", path, sqlite3_errmsg(db));
        sqlite3_close(db);
        return NULL;
    }
    return db;
}

static void column(sqlite3_stmt *st, int i, char *out, size_t cap) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    snprintf(out, cap, "%s", s ? s : "");
}

typedef struct { char name[256], date[64]; int64_t number; } row_t;          /* a row of the PS5's list */
typedef struct { char name[256], game_name[256], date[64]; int64_t number; } own_t;

static int read_row(sqlite3 *db, const char *title, const char *dir, row_t *out) {
    sqlite3_stmt *st = NULL; int found = 0;
    if (sqlite3_prepare_v2(db, SELECT_ROW, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, title, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, dir, -1, SQLITE_STATIC);
    int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) {
        column(st, 0, out->name, sizeof out->name);
        out->number = sqlite3_column_int64(st, 1);
        column(st, 2, out->date, sizeof out->date);
        found = 1;
    } else if (rc != SQLITE_DONE) found = -1;
    sqlite3_finalize(st);
    return found;
}

static int read_own(sqlite3 *own, const char *uid, const char *title, const char *dir, own_t *out) {
    sqlite3_stmt *st = NULL; int found = 0;
    if (sqlite3_prepare_v2(own, "SELECT name, game_name, game_number, date FROM names WHERE uid=?1 AND title=?2 AND dir=?3", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, uid, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, title, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 3, dir, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) {
        column(st, 0, out->name, sizeof out->name);
        column(st, 1, out->game_name, sizeof out->game_name);
        out->number = sqlite3_column_int64(st, 2);
        column(st, 3, out->date, sizeof out->date);
        found = 1;
    }
    sqlite3_finalize(st);
    return found;
}

/* ---------------------------------------------------------------- backups of the PS5's list */

static int newest_last(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int backup(const char *path, const char *uid, char *error, size_t cap) {
    char folder[512], place[640], part[660], buffer[16384];
    data_path(folder, sizeof folder, "backups");
    struct timeval now; gettimeofday(&now, NULL);
    snprintf(place, sizeof place, "%s/%s_%012lld%03d_savedata.db", folder, uid, (long long)now.tv_sec, (int)(now.tv_usec / 1000));
    snprintf(part, sizeof part, "%s.part", place);
    int in = open(path, O_RDONLY), out = in < 0 ? -1 : open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t n = -1;
    if (out >= 0) while ((n = read(in, buffer, sizeof buffer)) > 0) if (write(out, buffer, (size_t)n) != n) { n = -1; break; }
    int bad = errno;
    if (in >= 0) close(in);
    if (out >= 0 && (fsync(out) < 0 || close(out) < 0)) n = -1;
    if (n < 0 || rename(part, place) < 0) {
        unlink(part);
        snprintf(error, cap, "The backup of the PS5's list of saves failed (error %d). Nothing was changed.", bad);
        return -1;
    }
    /* only the newest ones of this player stay */
    DIR *d = opendir(folder); struct dirent *e; char *names[512]; int count = 0;
    if (!d) return 0;
    while ((e = readdir(d)) && count < 512)
        if (!strncmp(e->d_name, uid, strlen(uid)) && strlen(e->d_name) > 12 && !strcmp(e->d_name + strlen(e->d_name) - 12, "_savedata.db"))
            if ((names[count] = strdup(e->d_name))) count++;
    closedir(d);
    qsort(names, (size_t)count, sizeof *names, newest_last);
    for (int i = 0; i < count; i++) {
        if (i < count - BACKUPS_KEPT) { snprintf(place, sizeof place, "%s/%s", folder, names[i]); unlink(place); }
        free(names[i]);
    }
    return 0;
}

/* ---------------------------------------------------------------- renaming */

static int game_open(char *why, size_t cap) {
    char id[32];
    if (!running_app(id, sizeof id)) return 0;
    for (size_t i = 0; i < NGAMES; i++)
        if (!strncmp(id, GAMES[i].id, 9)) { snprintf(why, cap, "GTA VI is open. Close the game first."); return 1; }
    if (!id[0]) { snprintf(why, cap, "A game is open. Close it first."); return 1; }
    return 0;
}

static int valid_uid(const char *uid) { return *uid && strlen(uid) <= 8 && strspn(uid, "0123456789abcdefABCDEF") == strlen(uid); }

static int slot_dir(const char *title, const char *slot, char *dir, size_t cap) {
    int known = 0, n = atoi(slot);
    for (size_t i = 0; i < NGAMES; i++) known |= !strcmp(title, GAMES[i].id);
    if (!known || !*slot || strspn(slot, "0123456789") != strlen(slot) || strlen(slot) > 2 || n < 1 || n > 15) return -1;
    snprintf(dir, cap, "SAVEDATASARC%04d", n - 1);
    return 0;
}

/* Trims it, joins spaces, and refuses what the game can't show. */
static int clean_name(char *s, char *error, size_t cap) {
    char *w = s; int chars = 0, space = 0;
    for (unsigned char *r = (unsigned char *)s; *r;) {
        if (*r == ' ') { space = w > s; r++; continue; }
        int n = *r < 0x80 ? 1 : *r >= 0xC2 && *r < 0xE0 ? 2 : (*r & 0xF0) == 0xE0 ? 3 : *r >= 0xF0 && *r < 0xF5 ? 4 : 0;
        for (int i = 1; i < n; i++) if ((r[i] & 0xC0) != 0x80) n = 0;
        if (!n || *r < 0x20 || *r == 0x7F || (*r == 0xC2 && r[1] < 0xA0)) { snprintf(error, cap, "The name has a character in it that can't be shown."); return -1; }
        if (space) { *w++ = ' '; chars++; space = 0; }
        memmove(w, r, (size_t)n); w += n; r += n; chars++;
    }
    *w = 0;
    if (!chars) { snprintf(error, cap, "Type a name first."); return -1; }
    if (chars > NAME_MAX_CHARS || w - s > NAME_MAX_BYTES) { snprintf(error, cap, "The name is too long. %d characters fit.", NAME_MAX_CHARS); return -1; }
    return 0;
}

/* name NULL puts the game's own name back */
static int rename_save(const char *uid, const char *title, const char *dir, const char *name, char *error, size_t cap) {
    char path[512]; int ok = 0, started = 0;
    if (game_open(error, cap)) return -1;
    list_path(path, sizeof path, uid);
    sqlite3 *own = open_own(error, cap), *db = own ? open_db(path, SQLITE_OPEN_READWRITE, error, cap) : NULL;
    sqlite3_stmt *st = NULL; row_t row; own_t mine;
    if (!db) goto end;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
        snprintf(error, cap, "The PS5's list of saves is busy (%s). Nothing was changed. Try again.", sqlite3_errmsg(db));
        goto end;
    }
    started = 1;
    int there = read_row(db, title, dir, &row);
    if (there < 0) { snprintf(error, cap, "The PS5's list of saves can't be read: %s. Nothing was changed.", sqlite3_errmsg(db)); goto end; }
    if (!there) { snprintf(error, cap, "That save is not on the PS5 any more."); goto end; }
    int known = read_own(own, uid, title, dir, &mine);
    if (row.number) {                                        /* the game's own entry */
        snprintf(mine.game_name, sizeof mine.game_name, "%s", row.name); mine.number = row.number;
    } else if (!known || strcmp(mine.date, row.date)) {      /* renamed by something else: what the game called it is not known */
        mine.game_name[0] = 0; mine.number = 0;
    }
    if (!name) {
        if (row.number) { ok = 1; goto forget; }             /* it has it already */
        if (!mine.number) { snprintf(error, cap, "What the game called this save is not known here. Save over it in the game to get its own name back."); goto end; }
    }
    if (backup(path, uid, error, cap) < 0) goto end;
    if (name) {                                              /* first the way back, then the change */
        int rc = sqlite3_prepare_v2(own, "INSERT OR REPLACE INTO names VALUES (?1,?2,?3,?4,?5,?6,?7)", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_bind_text(st, 1, uid, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, title, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 3, dir, -1, SQLITE_STATIC); sqlite3_bind_text(st, 4, name, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 5, mine.game_name, -1, SQLITE_STATIC); sqlite3_bind_int64(st, 6, mine.number);
            sqlite3_bind_text(st, 7, row.date, -1, SQLITE_STATIC);
            rc = sqlite3_step(st);
        }
        sqlite3_finalize(st); st = NULL;
        if (rc != SQLITE_DONE) { snprintf(error, cap, "The game's own name could not be kept: %s. Nothing was changed.", sqlite3_errmsg(own)); goto end; }
    }
    int rc = sqlite3_prepare_v2(db, "UPDATE savedata SET sub_title=?1, user_param=?2 WHERE title_id=?3 AND dir_name=?4", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        sqlite3_bind_text(st, 1, name ? name : mine.game_name, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, name ? 0 : mine.number);
        sqlite3_bind_text(st, 3, title, -1, SQLITE_STATIC); sqlite3_bind_text(st, 4, dir, -1, SQLITE_STATIC);
        rc = sqlite3_step(st);
    }
    sqlite3_finalize(st); st = NULL;
    if (rc != SQLITE_DONE || sqlite3_changes(db) != 1 || sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
        snprintf(error, cap, "The PS5's list of saves could not be changed: %s", sqlite3_errmsg(db));
        goto end;
    }
    started = 0;
    if (read_row(db, title, dir, &row) != 1 || strcmp(row.name, name ? name : mine.game_name) || row.number != (name ? 0 : mine.number)) {
        snprintf(error, cap, "The PS5's list of saves did not keep the new name.");
        goto end;
    }
    ok = 1;
forget:
    if (!name && sqlite3_prepare_v2(own, "DELETE FROM names WHERE uid=?1 AND title=?2 AND dir=?3", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, uid, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, title, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 3, dir, -1, SQLITE_STATIC); sqlite3_step(st);
        sqlite3_finalize(st);
    }
end:
    if (started) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    sqlite3_close(db); sqlite3_close(own);
    return ok ? 0 : -1;
}

/* ---------------------------------------------------------------- what the page shows */

static void player_name(const char *uid, char *out, size_t cap) {
    char path[512], raw[17] = {0};
    snprintf(path, sizeof path, "%s/user/home/%s/username.dat", root(), uid);
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { if (read(fd, raw, 16) < 0) raw[0] = 0; close(fd); }
    for (char *c = raw; *c; c++) if ((unsigned char)*c >= 0x80 || (unsigned char)*c < 0x20) *c = '?';
    if (raw[0]) snprintf(out, cap, "%s", raw); else snprintf(out, cap, "User %s", uid);
}

static void list_saves(text_t *out) {
    char path[512], why[128] = "", error[256] = "";
    int open_now = game_open(why, sizeof why), first = 1;
    sqlite3 *own = open_own(error, sizeof error);
    add(out, "{\"version\":\"%s\",\"max\":%d,\"blocked\":", VERSION, NAME_MAX_CHARS);
    add_string(out, open_now ? why : "");
    add(out, ",\"groups\":[");
    snprintf(path, sizeof path, "%s/system_data/savedata_prospero", root());
    DIR *d = opendir(path); struct dirent *e;
    while (d && own && (e = readdir(d))) {
        if (!valid_uid(e->d_name)) continue;
        struct stat s;
        list_path(path, sizeof path, e->d_name);
        if (stat(path, &s) < 0) continue;
        sqlite3 *db = open_db(path, SQLITE_OPEN_READWRITE, error, sizeof error);      /* read and write, so a left-over journal is handled */
        if (!db) continue;
        for (size_t g = 0; g < NGAMES; g++) {
            int any = 0;
            for (int slot = 1; slot <= 15; slot++) {
                char dir[32]; row_t row; own_t mine;
                snprintf(dir, sizeof dir, "SAVEDATASARC%04d", slot - 1);
                int there = read_row(db, GAMES[g].id, dir, &row);
                if (there < 0) { snprintf(error, sizeof error, "The PS5's list of saves can't be read: %s", sqlite3_errmsg(db)); break; }
                if (!there) continue;
                if (!any++) {
                    char who[32]; player_name(e->d_name, who, sizeof who);
                    add(out, "%s{\"uid\":\"%s\",\"title\":\"%s\",\"region\":\"%s\",\"player\":", first ? "" : ",", e->d_name, GAMES[g].id, GAMES[g].region);
                    add_string(out, who); add(out, ",\"saves\":["); first = 0;
                }
                int known = read_own(own, e->d_name, GAMES[g].id, dir, &mine), same = known && !strcmp(mine.date, row.date);
                add(out, "%s{\"slot\":%d,\"name\":", any > 1 ? "," : "", slot); add_string(out, row.name);
                add(out, ",\"date\":"); add_string(out, row.date);
                add(out, ",\"percent\":%d,\"renamed\":%s,\"game\":", row.number ? (int)((((row.number >> 18) & 0x7F) * 200 + 127) / 254) : -1, row.number ? "false" : "true");
                add_string(out, !row.number && same && mine.number ? mine.game_name : "");
                add(out, ",\"lost\":"); add_string(out, row.number && known ? mine.name : "");       /* the game has saved over it */
                add(out, "}");
            }
            if (any) add(out, "]}");
        }
        sqlite3_close(db);
    }
    if (d) closedir(d); else snprintf(error, sizeof error, "The PS5's list of saves was not found.");
    sqlite3_close(own);
    add(out, "],\"error\":"); add_string(out, error); add(out, "}");
}

/* ---------------------------------------------------------------- the web server */

static void send_all(int s, const char *p, size_t n) {
    while (n) { ssize_t k = send(s, p, n, MSG_NOSIGNAL); if (k <= 0) return; p += k; n -= (size_t)k; }
}

static void answer(int s, const char *status, const char *kind, const char *body, size_t n) {
    char head[512];
    int k = snprintf(head, sizeof head, "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n\r\n", status, kind, n);
    send_all(s, head, (size_t)k); send_all(s, body, n);
}

static void answer_result(int s, const char *error) {
    text_t t = {0};
    if (*error) { add(&t, "{\"error\":"); add_string(&t, error); add(&t, "}"); } else add(&t, "{\"ok\":true}");
    if (t.at) answer(s, "200 OK", "application/json", t.at, t.len);
    free(t.at);
}

/* a field of a form, decoded; -1 when it is missing, too long or has a zero in it */
static int field(const char *body, const char *key, char *out, size_t cap) {
    size_t k = strlen(key), n = 0;
    for (const char *p = body; p; p = strchr(p, '&'), p = p ? p + 1 : NULL) {
        if (strncmp(p, key, k) || p[k] != '=') continue;
        for (p += k + 1; *p && *p != '&'; p++) {
            int c = (unsigned char)*p;
            if (c == '+') c = ' ';
            else if (c == '%') {
                if (!isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2])) return -1;
                char hex[3] = {p[1], p[2], 0}; c = (int)strtol(hex, NULL, 16); p += 2;
            }
            if (!c || n + 1 >= cap) return -1;
            out[n++] = (char)c;
        }
        out[n] = 0;
        return 0;
    }
    return -1;
}

static const char *header(const char *request, const char *name) {
    size_t n = strlen(name);
    for (const char *p = strstr(request, "\r\n"); p; p = strstr(p, "\r\n")) {
        p += 2;
        if (!strncasecmp(p, name, n) && p[n] == ':') { p += n + 1; while (*p == ' ') p++; return p; }
    }
    return NULL;
}

static void serve(int s) {
    char in[8192], error[512] = "", uid[16], title[16], slot[8], name[512], dir[32];
    size_t n = 0; char *body = NULL;
    while (n < sizeof in - 1 && !body) {
        ssize_t k = recv(s, in + n, sizeof in - 1 - n, 0);
        if (k <= 0) return;
        n += (size_t)k; in[n] = 0; body = strstr(in, "\r\n\r\n");
    }
    if (!body) return answer(s, "431 Too Large", "text/plain", "", 0);
    *body = 0; body += 4;                                   /* the headers end here */
    const char *host = header(in, "Host"), *length = header(in, "Content-Length");
    /* Only by address: another site's name can't be pointed here. */
    if (!host || strspn(host, "0123456789.:") != strcspn(host, "\r\n")) return answer(s, "403 Forbidden", "text/plain", "Open this page by the PS5's address.", 36);
    int post = !strncmp(in, "POST ", 5);
    if (!post && strncmp(in, "GET ", 4)) return answer(s, "405 Method Not Allowed", "text/plain", "", 0);
    char *path = in + (post ? 5 : 4), *space = strchr(path, ' ');
    if (!space) return;
    char after = *space; *space = 0;
    if (!post) {
        if (!strcmp(path, "/")) return answer(s, "200 OK", "text/html; charset=utf-8", page_start, (size_t)(page_end - page_start));
        if (strcmp(path, "/api/saves")) return answer(s, "404 Not Found", "text/plain", "", 0);
        text_t t = {0};
        pthread_mutex_lock(&lock); list_saves(&t); pthread_mutex_unlock(&lock);
        if (t.at) answer(s, "200 OK", "application/json", t.at, t.len);
        free(t.at);
        return;
    }
    *space = after;
    int ours = header(in, "X-Save-Names") != NULL;           /* another site's page can't send this without asking first */
    *space = 0;
    if (!ours) return answer(s, "403 Forbidden", "text/plain", "", 0);
    size_t want = length ? (size_t)strtoul(length, NULL, 10) : 0;
    if (want > sizeof in - 1 - (size_t)(body - in)) return answer(s, "413 Too Large", "text/plain", "", 0);
    while ((size_t)(in + n - body) < want) {
        ssize_t k = recv(s, in + n, sizeof in - 1 - n, 0);
        if (k <= 0) return;
        n += (size_t)k; in[n] = 0;
    }
    body[want] = 0;
    if (!strcmp(path, "/api/stop")) { stopping = 1; return answer_result(s, ""); }
    int renaming = !strcmp(path, "/api/rename");
    if (!renaming && strcmp(path, "/api/reset")) return answer(s, "404 Not Found", "text/plain", "", 0);
    if (field(body, "uid", uid, sizeof uid) || !valid_uid(uid) || field(body, "title", title, sizeof title) ||
        field(body, "slot", slot, sizeof slot) || slot_dir(title, slot, dir, sizeof dir)) return answer_result(s, "That save is not known.");
    if (renaming && field(body, "name", name, sizeof name)) return answer_result(s, "The name is too long.");
    if (renaming && clean_name(name, error, sizeof error)) return answer_result(s, error);
    pthread_mutex_lock(&lock);
    int bad = rename_save(uid, title, dir, renaming ? name : NULL, error, sizeof error);
    pthread_mutex_unlock(&lock);
    answer_result(s, bad ? error : "");
}

static void *connection(void *arg) {
    int s = (int)(intptr_t)arg;
    struct timeval wait = {.tv_sec = 10};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
    serve(s);
    shutdown(s, SHUT_WR); close(s);
    return NULL;
}

static int listen_here(void) {
    struct sockaddr_in a = {0};
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(PORT);
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 16) < 0) { close(s); return -1; }
    return s;
}

static void stop_older_one(void) {
    static const char ask[] = "POST /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Save-Names: 1\r\nContent-Length: 0\r\n\r\n";
    struct sockaddr_in a = {0}; char dump[256]; struct timeval wait = {.tv_sec = 2};
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return;
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(PORT);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (!connect(s, (struct sockaddr *)&a, sizeof a)) { send_all(s, ask, sizeof ask - 1); while (recv(s, dump, sizeof dump, 0) > 0) {} }
    close(s);
}

/* The PS5's address in the home network. Nothing is sent: connecting a UDP socket only picks the way out. */
static void own_address(char *out, size_t cap) {
    struct sockaddr_in a = {0}; socklen_t n = sizeof a; char text[32];
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    snprintf(out, cap, "the PS5's address");
    if (s < 0) return;
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(0xC0000201); a.sin_port = htons(9);       /* 192.0.2.1, an address for examples */
    if (!connect(s, (struct sockaddr *)&a, sizeof a) && !getsockname(s, (struct sockaddr *)&a, &n) && inet_ntop(AF_INET, &a.sin_addr, text, sizeof text))
        snprintf(out, cap, "http://%s", text);
    close(s);
}

int main(void) {
    char path[512], message[256], address[64]; int s = -1;
    privileges();
    signal(SIGPIPE, SIG_IGN); signal(SIGHUP, SIG_IGN);
    data_path(path, sizeof path, ""); mkdir(path, 0777);
    data_path(path, sizeof path, "backups"); mkdir(path, 0777);
    stop_older_one();
    for (int i = 0; i < 20 && (s = listen_here()) < 0; i++) usleep(250000);
    if (s < 0) {
        snprintf(message, sizeof message, "GTA VI Save Names could not start: port %d is in use.", PORT);
        notify(message);
        return 1;
    }
    own_address(address, sizeof address);
    snprintf(message, sizeof message, "GTA VI Save Names is ready.\nOn your phone, open %s:%d", address, PORT);
    notify(message);
    time_t last = time(NULL);
    while (!stopping) {
        time_t now = time(NULL);
        if (s >= 0 && now - last > 30) { close(s); s = -1; }  /* the PS5 was in rest mode, the old socket may be dead */
        last = now;
        if (s < 0 && (s = listen_here()) < 0) { sleep(1); last = time(NULL); continue; }
        fd_set set; FD_ZERO(&set); FD_SET(s, &set);
        struct timeval wait = {.tv_usec = 250000};
        int ready = select(s + 1, &set, NULL, NULL, &wait);
        if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
        int c = ready < 0 ? -1 : accept(s, NULL, NULL);
        if (c < 0) { if (errno != EINTR && errno != EAGAIN && errno != ECONNABORTED) { close(s); s = -1; sleep(1); last = time(NULL); } continue; }
        pthread_t t; pthread_attr_t a;
        pthread_attr_init(&a); pthread_attr_setstacksize(&a, 1024 * 1024); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &a, connection, (void *)(intptr_t)c)) close(c);
        pthread_attr_destroy(&a);
    }
    if (s >= 0) close(s);
    pthread_mutex_lock(&lock);                               /* a rename under way ends first */
    usleep(300000);
    return 0;
}
