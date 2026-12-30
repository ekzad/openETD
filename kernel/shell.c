#include "shell.h"
#include "tty.h"
#include "vbe.h"
#include "keyboard.h"
#include "pit.h"
#include "etdfs.h"
#include "blackbox.h"
#include "string.h"
#include "commands.h"

#ifndef OPENETD_VERSION
#define OPENETD_VERSION "0.5"
#endif

#define CMD_BUF_SIZE 256

static void sh_print(const char *s) {
    vp_write(VP_SHELL, s, COLOR_WHITE);
}

static void sh_print_color(const char *s, uint32_t color) {
    vp_write(VP_SHELL, s, color);
}

static bool take_token(const char **cursor, char *out, size_t cap) {
    const char *p = *cursor;
    while (*p == ' ') p++;
    if (*p == '\0') {
        *cursor = p;
        return false;
    }

    size_t n = 0;
    while (*p != '\0' && *p != ' ') {
        if (n + 1u >= cap) return false;
        out[n++] = *p++;
    }
    out[n] = '\0';
    while (*p == ' ') p++;
    *cursor = p;
    return true;
}

static void cmd_help(void) {
    sh_print_color("Available openETD v" OPENETD_VERSION " Commands:\n", COLOR_WHITE);
    sh_print("  help               - Display this command list\n");
    sh_print("  echo <text>        - Print text to screen\n");
    sh_print("  pwd                - Print current working directory\n");
    sh_print("  cd [path]          - Change directory (default /)\n");
    sh_print("  ls [path]          - List files and directories on openETDFS\n");
    sh_print("  mkdir <path>       - Create a directory\n");
    sh_print("  mkfile <p> [text]  - Create a file (with optional initial text)\n");
    sh_print("  write <p> <text>   - Write or overwrite a file with text\n");
    sh_print("  cat <path>         - Display contents of a file\n");
    sh_print("  rm <path>          - Remove a file or empty directory\n");
    sh_print("  mv <src> <dst>     - Move or rename a file or directory\n");
    sh_print("  cp <src> <dst>     - Copy a file\n");
    sh_print("  disks              - List detected IDE/ATA/ATAPI drives and active volume\n");
    sh_print("  disktest           - Run safe R/W test on mounted openETDFS disk\n");
    sh_print("  diskread <lba>     - Read and hex-dump 512 bytes from active disk LBA\n");
    sh_print("  ticks              - Show system uptime ticks (100 Hz PIT)\n");
    sh_print("  blackbox [cmd]     - Inspect last-words buffer (status | clear | last <n>)\n");
    sh_print("  reboot             - Warm reboot (preserves ETDB blackbox & openETDFS)\n");
    sh_print("  clear              - Clear the active viewport\n");
    sh_print("  trigopan [pf|gp]   - Trigger manual or simulated fault panic | HALTS KERNEL\n");
}

static void execute_command(char *line) {
    while (*line == ' ') line++;
    size_t len = strlen(line);
    while (len > 0 && line[len - 1] == ' ') {
        line[--len] = '\0';
    }
    if (*line == '\0') return;

    if (strcmp(line, "help") == 0) {
        cmd_help();
    } else if (strcmp(line, "trigopan") == 0) {
        cmd_kernelpanic("On-command panic trigger (trigopan)");
    } else if (strncmp(line, "trigopan ", 9) == 0) {
        cmd_kernelpanic(line + 9);
    } else if (strcmp(line, "echo") == 0) {
        sh_print("\n");
    } else if (strncmp(line, "echo ", 5) == 0) {
        sh_print(line + 5);
        sh_print("\n");
    } else if (strcmp(line, "pwd") == 0) {
        etdfs_pwd();
    } else if (strcmp(line, "cd") == 0) {
        etdfs_cd("/");
    } else if (strncmp(line, "cd ", 3) == 0) {
        const char *p = line + 3;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p != '\0') {
            sh_print_color("Usage: cd [path]\n", COLOR_RED);
        } else {
            etdfs_cd(path);
        }
    } else if (strcmp(line, "ls") == 0) {
        etdfs_list_files();
    } else if (strncmp(line, "ls ", 3) == 0) {
        const char *p = line + 3;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p != '\0') {
            sh_print_color("Usage: ls [path]\n", COLOR_RED);
        } else {
            etdfs_list_path(path);
        }
    } else if (strcmp(line, "mkdir") == 0) {
        sh_print_color("Usage: mkdir <path>\n", COLOR_RED);
    } else if (strncmp(line, "mkdir ", 6) == 0) {
        const char *p = line + 6;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p != '\0') {
            sh_print_color("Usage: mkdir <path>\n", COLOR_RED);
        } else {
            etdfs_mkdir(path);
        }
    } else if (strcmp(line, "mkfile") == 0) {
        sh_print_color("Usage: mkfile <path> [text]\n", COLOR_RED);
    } else if (strncmp(line, "mkfile ", 7) == 0) {
        const char *p = line + 7;
        char path[128];
        if (!take_token(&p, path, sizeof(path))) {
            sh_print_color("Usage: mkfile <path> [text]\n", COLOR_RED);
        } else {
            etdfs_mkfile(path, p);
        }
    } else if (strcmp(line, "write") == 0) {
        sh_print_color("Usage: write <path> <text>\n", COLOR_RED);
    } else if (strncmp(line, "write ", 6) == 0) {
        const char *p = line + 6;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p == '\0') {
            sh_print_color("Usage: write <path> <text>\n", COLOR_RED);
        } else {
            etdfs_write_path(path, (const uint8_t *)p, (uint32_t)strlen(p));
        }
    } else if (strcmp(line, "cat") == 0) {
        sh_print_color("Usage: cat <path>\n", COLOR_RED);
    } else if (strncmp(line, "cat ", 4) == 0) {
        const char *p = line + 4;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p != '\0') {
            sh_print_color("Usage: cat <path>\n", COLOR_RED);
        } else {
            etdfs_cat(path);
        }
    } else if (strcmp(line, "rm") == 0) {
        sh_print_color("Usage: rm <path>\n", COLOR_RED);
    } else if (strncmp(line, "rm ", 3) == 0) {
        const char *p = line + 3;
        char path[128];
        if (!take_token(&p, path, sizeof(path)) || *p != '\0') {
            sh_print_color("Usage: rm <path>\n", COLOR_RED);
        } else {
            etdfs_rm(path);
        }
    } else if (strcmp(line, "mv") == 0) {
        sh_print_color("Usage: mv <src> <dst>\n", COLOR_RED);
    } else if (strncmp(line, "mv ", 3) == 0) {
        const char *p = line + 3;
        char src[128];
        char dst[128];
        if (!take_token(&p, src, sizeof(src)) || !take_token(&p, dst, sizeof(dst)) || *p != '\0') {
            sh_print_color("Usage: mv <src> <dst>\n", COLOR_RED);
        } else {
            etdfs_mv(src, dst);
        }
    } else if (strcmp(line, "cp") == 0) {
        sh_print_color("Usage: cp <src> <dst>\n", COLOR_RED);
    } else if (strncmp(line, "cp ", 3) == 0) {
        const char *p = line + 3;
        char src[128];
        char dst[128];
        if (!take_token(&p, src, sizeof(src)) || !take_token(&p, dst, sizeof(dst)) || *p != '\0') {
            sh_print_color("Usage: cp <src> <dst>\n", COLOR_RED);
        } else {
            etdfs_cp(src, dst);
        }
    } else if (strcmp(line, "disks") == 0) {
        cmd_disks();
    } else if (strcmp(line, "disktest") == 0) {
        cmd_disktest();
    } else if (strcmp(line, "diskread") == 0) {
        cmd_diskread("0");
    } else if (strncmp(line, "diskread ", 9) == 0) {
        cmd_diskread(line + 9);
    } else if (strcmp(line, "ticks") == 0) {
        uint32_t t = pit_get_ticks();
        sh_print("System ticks: ");
        vp_print_dec(VP_SHELL, t, COLOR_WHITE);
        sh_print(" (");
        vp_print_dec(VP_SHELL, t / 100u, COLOR_WHITE);
        sh_print("s)\n");
    } else if (strcmp(line, "blackbox") == 0) {
        blackbox_dump_console(0);
    } else if (strcmp(line, "blackbox status") == 0) {
        blackbox_print_status();
    } else if (strcmp(line, "blackbox clear") == 0) {
        blackbox_clear();
        blackbox_log(BB_EV_CLEAR, 0, 0, 0, 0);
        sh_print_color("Blackbox ring buffer cleared.\n", COLOR_LIGHT_GRAY);
    } else if (strncmp(line, "blackbox last ", 14) == 0) {
        const char *p = line + 14;
        while (*p == ' ') p++;
        uint32_t n = 0;
        bool ok = (*p >= '0' && *p <= '9');
        while (*p >= '0' && *p <= '9') {
            uint32_t d = (uint32_t)(*p - '0');
            if (n > (UINT32_MAX - d) / 10u) { ok = false; break; }
            n = n * 10u + d;
            p++;
        }
        while (*p == ' ') p++;
        if (!ok || n == 0 || *p != '\0') {
            sh_print_color("Usage: blackbox last <count> (example: blackbox last 10)\n", COLOR_RED);
        } else {
            blackbox_dump_console(n);
        }
    } else if (strncmp(line, "blackbox ", 9) == 0) {
        sh_print_color("Usage: blackbox [status | clear | last <count>]\n", COLOR_RED);
    } else if (strcmp(line, "reboot") == 0) {
        cmd_reboot();
    } else if (strcmp(line, "clear") == 0) {
        vp_clear_active();
    } else {
        sh_print_color("unknown command: '", COLOR_RED);
        sh_print_color(line, COLOR_RED);
        sh_print_color("' - type 'help' to see valid commands.\n", COLOR_RED);
    }
}

static void print_prompt(void) {
    char path[VP_LINE_LEN];
    etdfs_get_cwd_path(path, sizeof(path));
    sh_print_color("[", COLOR_GRAY);
    sh_print_color(path, COLOR_LIGHT_GRAY);
    sh_print_color("]# ", COLOR_WHITE);
}

void shell_run(void) {
    char cmd_buf[CMD_BUF_SIZE];
    uint32_t idx = 0;

    for (;;) {
        print_prompt();
        idx = 0;

        for (;;) {
            char c = keyboard_getchar();
            if (vp_current() != VP_SHELL) continue;

            if (c == '\n') {
                vp_write(VP_SHELL, "\n", COLOR_WHITE);
                cmd_buf[idx] = '\0';
                execute_command(cmd_buf);
                break;
            } else if (c == '\b') {
                if (idx > 0) {
                    idx--;
                    vp_write(VP_SHELL, "\b", COLOR_WHITE);
                }
            } else if ((uint8_t)c >= 32 && (uint8_t)c <= 126 && idx < CMD_BUF_SIZE - 1) {
                cmd_buf[idx++] = c;
                char tmp[2] = { c, '\0' };
                vp_write(VP_SHELL, tmp, COLOR_WHITE);
            }
        }
    }
}
