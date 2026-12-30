#ifndef OPENETD_COMMANDS_H
#define OPENETD_COMMANDS_H

void cmd_kernelpanic(const char *arg);
void cmd_disks(void);
void cmd_disktest(void);
void cmd_diskread(const char *arg);
void cmd_reboot(void);

#endif
