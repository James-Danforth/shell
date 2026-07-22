#include "editor.h"
#include "ai.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#else
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#endif

#define CTRL_KEY(k) ((k) & 0x1f)

struct erow {
    char *chars;
    int size;
};

struct editorConfig {
    int cx, cy;
    int rowoff;
    int coloff;
    int screenrows;
    int screencols;
    int numrows;
    struct erow *row;
    bool modified;
    char *filename;
    char statusmsg[80];
#ifndef _WIN32
    struct termios orig_termios;
    bool raw_mode;
#endif
};

static struct editorConfig E;

#ifndef _WIN32
static void disableRawMode(void) {
    if (E.raw_mode) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &E.orig_termios);
        E.raw_mode = false;
    }
}

static void enableRawMode(void) {
    if (!E.raw_mode) {
        tcgetattr(STDIN_FILENO, &E.orig_termios);
        struct termios raw = E.orig_termios;
        raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_oflag &= ~(OPOST);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
        E.raw_mode = true;
        atexit(disableRawMode);
    }
}
#endif

static void getWindowSize(int *rows, int *cols) {
#ifdef _WIN32
    HANDLE hOut = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hOut != INVALID_HANDLE_VALUE) {
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(hOut, &csbi)) {
            *cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
            *rows = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        } else {
            *cols = 80;
            *rows = 24;
        }
        CloseHandle(hOut);
    } else {
        *cols = 80;
        *rows = 24;
    }
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == -1 || ws.ws_col == 0) {
        *cols = 80;
        *rows = 24;
    } else {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
    }
#endif
}

static void editorFreeRow(struct erow *row) {
    free(row->chars);
}

static void editorInsertRow(int at, const char *s, size_t len) {
    if (at < 0 || at > E.numrows) return;
    E.row = realloc(E.row, sizeof(struct erow) * (E.numrows + 1));
    memmove(&E.row[at + 1], &E.row[at], sizeof(struct erow) * (E.numrows - at));
    E.row[at].size = (int)len;
    E.row[at].chars = malloc(len + 1);
    memcpy(E.row[at].chars, s, len);
    E.row[at].chars[len] = '\0';
    E.numrows++;
    E.modified = true;
}

static void editorRowInsertChar(struct erow *row, int at, int c) {
    if (at < 0 || at > row->size) at = row->size;
    row->chars = realloc(row->chars, row->size + 2);
    memmove(&row->chars[at + 1], &row->chars[at], row->size - at + 1);
    row->size++;
    row->chars[at] = c;
    E.modified = true;
}

static void editorRowDeleteChar(struct erow *row, int at) {
    if (at < 0 || at >= row->size) return;
    memmove(&row->chars[at], &row->chars[at + 1], row->size - at);
    row->size--;
    E.modified = true;
}

static void editorRowAppendString(struct erow *row, const char *s, size_t len) {
    row->chars = realloc(row->chars, row->size + len + 1);
    memcpy(&row->chars[row->size], s, len);
    row->size += (int)len;
    row->chars[row->size] = '\0';
    E.modified = true;
}

static void editorDelRow(int at) {
    if (at < 0 || at >= E.numrows) return;
    editorFreeRow(&E.row[at]);
    memmove(&E.row[at], &E.row[at + 1], sizeof(struct erow) * (E.numrows - at - 1));
    E.numrows--;
    E.modified = true;
}

static void editorInsertChar(int c) {
    if (E.cy == E.numrows) {
        editorInsertRow(E.numrows, "", 0);
    }
    editorRowInsertChar(&E.row[E.cy], E.cx, c);
    E.cx++;
}

static void editorDeleteChar(void) {
    if (E.cy == E.numrows) return;
    if (E.cx == 0 && E.cy == 0) return;
    struct erow *row = &E.row[E.cy];
    if (E.cx > 0) {
        editorRowDeleteChar(row, E.cx - 1);
        E.cx--;
    } else {
        E.cx = E.row[E.cy - 1].size;
        editorRowAppendString(&E.row[E.cy - 1], row->chars, row->size);
        editorDelRow(E.cy);
        E.cy--;
    }
}

static char *editorRowsToString(int *buflen) {
    int totlen = 0;
    for (int i = 0; i < E.numrows; i++) {
        totlen += E.row[i].size + 1;
    }
    *buflen = totlen;
    char *buf = malloc(totlen + 1);
    char *p = buf;
    for (int i = 0; i < E.numrows; i++) {
        memcpy(p, E.row[i].chars, E.row[i].size);
        p += E.row[i].size;
        *p = '\n';
        p++;
    }
    *p = '\0';
    return buf;
}

static void editorOpen(const char *filename) {
    free(E.filename);
    E.filename = strdup(filename);
    FILE *fp = fopen(filename, "r");
    if (!fp) return;
    char *line = NULL;
    size_t linecap = 0;
    int linelen;
    
    // Custom portable line reader
    char readbuf[4096];
    size_t readlen = 0;
    while (fgets(readbuf, sizeof(readbuf), fp) != NULL) {
        size_t len = strlen(readbuf);
        if (len > 0 && readbuf[len - 1] == '\n') {
            len--;
        }
        if (len > 0 && readbuf[len - 1] == '\r') {
            len--;
        }
        editorInsertRow(E.numrows, readbuf, len);
    }
    fclose(fp);
    E.modified = false;
}

static void editorSave(void) {
    if (E.filename == NULL) return;
    int len;
    char *buf = editorRowsToString(&len);
    FILE *fp = fopen(E.filename, "w");
    if (fp != NULL) {
        fwrite(buf, 1, len, fp);
        fclose(fp);
        E.modified = false;
        snprintf(E.statusmsg, sizeof(E.statusmsg), "Saved %s successfully.", E.filename);
    } else {
        snprintf(E.statusmsg, sizeof(E.statusmsg), "Error: Could not save %s.", E.filename);
    }
    free(buf);
}

static void editorScroll(void) {
    if (E.cy < E.rowoff) {
        E.rowoff = E.cy;
    }
    if (E.cy >= E.rowoff + E.screenrows) {
        E.rowoff = E.cy - E.screenrows + 1;
    }
    if (E.cx < E.coloff) {
        E.coloff = E.cx;
    }
    if (E.cx >= E.coloff + E.screencols) {
        E.coloff = E.cx - E.screencols + 1;
    }
}

static void editorDrawRows(char **ab, int *ab_len, int *ab_cap) {
    auto void abAppend(const char *s, int len) {
        if (*ab_len + len >= *ab_cap) {
            *ab_cap = (*ab_len + len) * 2;
            *ab = realloc(*ab, *ab_cap);
        }
        memcpy(*ab + *ab_len, s, len);
        *ab_len += len;
    }

    for (int y = 0; y < E.screenrows; y++) {
        int filerow = y + E.rowoff;
        if (filerow >= E.numrows) {
            if (E.numrows == 0 && y == E.screenrows / 3) {
                char welcome[80];
                int welcomelen = snprintf(welcome, sizeof(welcome),
                    "IShell AI Text Editor -- Version 1.0");
                if (welcomelen > E.screencols) welcomelen = E.screencols;
                int padding = (E.screencols - welcomelen) / 2;
                if (padding) {
                    abAppend("~", 1);
                    padding--;
                }
                while (padding--) abAppend(" ", 1);
                abAppend(welcome, welcomelen);
            } else {
                abAppend("~", 1);
            }
        } else {
            int len = E.row[filerow].size - E.coloff;
            if (len < 0) len = 0;
            if (len > E.screencols) len = E.screencols;
            if (len > 0) {
                abAppend(&E.row[filerow].chars[E.coloff], len);
            }
        }
        abAppend("\x1b[K", 3);
        abAppend("\r\n", 2);
    }
}

static void editorDrawStatusBar(char **ab, int *ab_len, int *ab_cap) {
    auto void abAppend(const char *s, int len) {
        if (*ab_len + len >= *ab_cap) {
            *ab_cap = (*ab_len + len) * 2;
            *ab = realloc(*ab, *ab_cap);
        }
        memcpy(*ab + *ab_len, s, len);
        *ab_len += len;
    }

    abAppend("\x1b[7m", 4);
    char status[80], rstatus[80];
    int len = snprintf(status, sizeof(status), "%.20s - %d lines %s",
        E.filename ? E.filename : "[No Name]", E.numrows,
        E.modified ? "(modified)" : "");
    int rlen = snprintf(rstatus, sizeof(rstatus), "%d/%d", E.cy + 1, E.numrows);
    if (len > E.screencols) len = E.screencols;
    abAppend(status, len);
    while (len < E.screencols) {
        if (E.screencols - len == rlen) {
            abAppend(rstatus, rlen);
            break;
        } else {
            abAppend(" ", 1);
            len++;
        }
    }
    abAppend("\x1b[m\r\n", 5);
}

static void editorDrawMessageBar(char **ab, int *ab_len, int *ab_cap) {
    auto void abAppend(const char *s, int len) {
        if (*ab_len + len >= *ab_cap) {
            *ab_cap = (*ab_len + len) * 2;
            *ab = realloc(*ab, *ab_cap);
        }
        memcpy(*ab + *ab_len, s, len);
        *ab_len += len;
    }

    abAppend("\x1b[K", 3);
    int msglen = (int)strlen(E.statusmsg);
    if (msglen > E.screencols) msglen = E.screencols;
    if (msglen > 0) {
        abAppend(E.statusmsg, msglen);
    }
}

static void editorRefreshScreen(void) {
    editorScroll();
    int cap = 4096;
    char *ab = malloc(cap);
    int len = 0;
    
    auto void abAppend(const char *s, int l) {
        if (len + l >= cap) {
            cap = (len + l) * 2;
            ab = realloc(ab, cap);
        }
        memcpy(ab + len, s, l);
        len += l;
    }

    abAppend("\x1b[?25l", 6);
    abAppend("\x1b[H", 3);
    editorDrawRows(&ab, &len, &cap);
    editorDrawStatusBar(&ab, &len, &cap);
    editorDrawMessageBar(&ab, &len, &cap);
    
    char buf[32];
    snprintf(buf, sizeof(buf), "\x1b[%d;%dH", (E.cy - E.rowoff) + 1, (E.cx - E.coloff) + 1);
    abAppend(buf, (int)strlen(buf));
    abAppend("\x1b[?25h", 6);
    
#ifdef _WIN32
    HANDLE hOut = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hOut != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(hOut, ab, len, &written, NULL);
        CloseHandle(hOut);
    }
#else
    write(STDOUT_FILENO, ab, len);
#endif
    free(ab);
}

static int editorReadKey(void) {
#ifdef _WIN32
    int ch = _getch();
    if (ch == 0 || ch == 0xE0) {
        int code = _getch();
        if (code == 72) return 'A'; // Arrow Up
        if (code == 80) return 'B'; // Arrow Down
        if (code == 77) return 'C'; // Arrow Right
        if (code == 75) return 'D'; // Arrow Left
    }
    return ch;
#else
    char ch;
    ssize_t n;
    while ((n = read(STDIN_FILENO, &ch, 1)) != 1) {
        if (n == -1) return 0;
    }
    if (ch == 27) {
        char seq[3];
        if (read(STDIN_FILENO, &seq[0], 1) != 1) return 27;
        if (read(STDIN_FILENO, &seq[1], 1) != 1) return 27;
        if (seq[0] == '[') {
            if (seq[1] >= '0' && seq[1] <= '9') {
                if (read(STDIN_FILENO, &seq[2], 1) != 1) return 27;
                if (seq[2] == '~') {
                    switch (seq[1]) {
                        case '3': return 127; // Delete
                    }
                }
            } else {
                switch (seq[1]) {
                    case 'A': return 'A'; // Up
                    case 'B': return 'B'; // Down
                    case 'C': return 'C'; // Right
                    case 'D': return 'D'; // Left
                }
            }
        }
        return 27;
    }
    return ch;
#endif
}

static void editorMoveCursor(int key) {
    struct erow *row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];
    switch (key) {
        case 'D': // Left
            if (E.cx > 0) {
                E.cx--;
            } else if (E.cy > 0) {
                E.cy--;
                E.cx = E.row[E.cy].size;
            }
            break;
        case 'C': // Right
            if (row && E.cx < row->size) {
                E.cx++;
            } else if (row && E.cx == row->size && E.cy < E.numrows - 1) {
                E.cy++;
                E.cx = 0;
            }
            break;
        case 'A': // Up
            if (E.cy > 0) {
                E.cy--;
            }
            break;
        case 'B': // Down
            if (E.cy < E.numrows - 1) {
                E.cy++;
            }
            break;
    }
    row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];
    int rowlen = row ? row->size : 0;
    if (E.cx > rowlen) {
        E.cx = rowlen;
    }
}

static void handleAIQuery(int start_idx, int end_idx, const char *query) {
    strcpy(E.statusmsg, "AI is generating code...");
    editorRefreshScreen();

    // Reconstruct full content of file to provide as context
    int buflen;
    char *full_content = editorRowsToString(&buflen);

    char *response = ai_query_editor(full_content, query, E.filename ? E.filename : "untitled");
    free(full_content);

    if (response == NULL) {
        snprintf(E.statusmsg, sizeof(E.statusmsg), "AI Error: Failed to get response.");
        return;
    }

    // Delete the target ?? ... ?? query region
    struct erow *row = &E.row[E.cy];
    int query_len = end_idx - start_idx;
    for (int i = 0; i < query_len; i++) {
        editorRowDeleteChar(row, start_idx);
    }

    // Insert response lines
    char *line = strtok(response, "\n");
    bool first = true;
    while (line != NULL) {
        if (first) {
            // Insert in the current row at start_idx
            int len = (int)strlen(line);
            for (int i = 0; i < len; i++) {
                editorRowInsertChar(row, start_idx + i, line[i]);
            }
            E.cx = start_idx + len;
            first = false;
        } else {
            // Insert as a new row
            E.cy++;
            editorInsertRow(E.cy, line, strlen(line));
            E.cx = E.row[E.cy].size;
            row = &E.row[E.cy];
        }
        line = strtok(NULL, "\n");
    }
    
    free(response);
    snprintf(E.statusmsg, sizeof(E.statusmsg), "AI insertion complete.");
    E.modified = true;
}

static void editorProcessKeypress(void) {
    static int quit_confirm = 0;
    int c = editorReadKey();
    if (c <= 0) return;

    if (c == CTRL_KEY('q')) {
        if (E.modified && quit_confirm < 1) {
            quit_confirm = 1;
            snprintf(E.statusmsg, sizeof(E.statusmsg), "WARNING! Unsaved changes. Press Ctrl+Q again to force exit.");
            return;
        }
        // Exit alternative screen buffer and show cursor
#ifdef _WIN32
        HANDLE hOut = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (hOut != INVALID_HANDLE_VALUE) {
            const char *restore = "\x1b[?1049l\x1b[?25h";
            DWORD written;
            WriteFile(hOut, restore, (DWORD)strlen(restore), &written, NULL);
            CloseHandle(hOut);
        }
#else
        write(STDOUT_FILENO, "\x1b[?1049l\x1b[?25h", 12);
        disableRawMode();
#endif
        exit(0);
    }

    quit_confirm = 0; // reset quit confirmation

    if (c == CTRL_KEY('s')) {
        editorSave();
        return;
    }

    switch (c) {
        case '\r':
        case '\n': {
            if (E.cy < E.numrows) {
                struct erow *row = &E.row[E.cy];
                // Check if current row contains ?? AI trigger
                char *first_trigger = strstr(row->chars, "??");
                if (first_trigger != NULL) {
                    int start_idx = (int)(first_trigger - row->chars);
                    char *second_trigger = strstr(first_trigger + 2, "??");
                    if (second_trigger != NULL) {
                        // Case A: Inline completion (?? ... ??)
                        int end_idx = (int)(second_trigger + 2 - row->chars);
                        int query_len = (int)(second_trigger - (first_trigger + 2));
                        char *query = malloc(query_len + 1);
                        strncpy(query, first_trigger + 2, query_len);
                        query[query_len] = '\0';
                        
                        handleAIQuery(start_idx, end_idx, query);
                        free(query);
                        break;
                    } else {
                        // Case B: Block completion (?? ...)
                        int query_len = row->size - (start_idx + 2);
                        char *query = malloc(query_len + 1);
                        strcpy(query, first_trigger + 2);
                        
                        handleAIQuery(start_idx, row->size, query);
                        free(query);
                        break;
                    }
                }
            }
            
            // Standard Enter key logic
            if (E.cx == 0) {
                editorInsertRow(E.cy, "", 0);
                E.cy++;
            } else {
                struct erow *row = &E.row[E.cy];
                editorInsertRow(E.cy + 1, &row->chars[E.cx], row->size - E.cx);
                row = &E.row[E.cy];
                row->size = E.cx;
                row->chars[row->size] = '\0';
                E.cy++;
                E.cx = 0;
            }
            break;
        }
        case 8:    // Backspace
        case 127:  // DEL key
            editorDeleteChar();
            break;
        case 'A': // Up
        case 'B': // Down
        case 'C': // Right
        case 'D': // Left
            editorMoveCursor(c);
            break;
        default:
            if (c >= 32 && c < 127) {
                editorInsertChar(c);
            }
            break;
    }
}

static void initEditor(void) {
    E.cx = 0;
    E.cy = 0;
    E.rowoff = 0;
    E.coloff = 0;
    E.numrows = 0;
    E.row = NULL;
    E.modified = false;
    E.filename = NULL;
    E.statusmsg[0] = '\0';
#ifndef _WIN32
    E.raw_mode = false;
#endif
    getWindowSize(&E.screenrows, &E.screencols);
    E.screenrows -= 2; // Leave room for status bar and message bar
}

int launch_editor(const char *filename) {
    initEditor();
#ifndef _WIN32
    enableRawMode();
#endif
    
    // Enter alternative screen buffer
#ifdef _WIN32
    HANDLE hOut = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hOut != INVALID_HANDLE_VALUE) {
        const char *alt = "\x1b[?1049h";
        DWORD written;
        WriteFile(hOut, alt, (DWORD)strlen(alt), &written, NULL);
        CloseHandle(hOut);
    }
#else
    write(STDOUT_FILENO, "\x1b[?1049h", 8);
#endif

    editorOpen(filename);
    snprintf(E.statusmsg, sizeof(E.statusmsg), "HELP: Ctrl+S = save | Ctrl+Q = quit | ?? <query> = Ask AI");

    while (1) {
        editorRefreshScreen();
        editorProcessKeypress();
    }

    return 0;
}
