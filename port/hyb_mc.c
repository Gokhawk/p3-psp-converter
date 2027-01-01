/* hyb_mc.c: the PS2 memory card (libmc2, P3 0x5136f8..0x514900) as a folder of the game's directory: mc0/<dir>/<file>.
   Each request finishes at once; sceMc2CheckAsync then reports it once, like libmc2 (command code, result).
   Command codes and the result convention are libmc2's own (decomp src/sce/libmc2.c, include/Kernel/h_memcard.h):
   2 GetInfo, 3 Format, 5 Read, 6 Write, 7 CreateFile, 0xb Mkdir, 0xe Search; errors 0x8101xxxx, the game keeps the low half. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <psppower.h>
#include <stdio.h>
#include <string.h>

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);

#define MC_ERR(e) ((int)(0x81010000u | (e)))
enum { ENOENT_ = 0x02, EEXIST_ = 0x11, ENOSPC_ = 0x1c };

static int pending_cmd, pending_result;

/* A save is written over the old one, so a write cut in half would lose the slot: sleep waits for it (scePowerLock), and
   HOME waits in hyb_main.c exit_callback, after which no new write starts. */
int p4_save_guard = 1; /* 0: as before */
static volatile int writing, closing;
void hyb_mc_close(void)
{
    closing = p4_save_guard;
    int ms = 0;
    for (; p4_save_guard && writing && ms < 5000; ms += 10)
        sceKernelDelayThread(10 * 1000);
    if (ms)
        hyb_log("HOME: waited %d ms for the save\n", ms);
}
static void write_begin(void)
{
    writing = 1;
    if (closing) {
        writing = 0;
        for (;;) sceKernelSleepThread(); /* the program ends in a moment */
    }
    if (p4_save_guard) scePowerLock(0);
}
static void write_end(void)
{
    if (p4_save_guard) scePowerUnlock(0);
    writing = 0;
}

static int finish(int cmd, int result)
{
    pending_cmd = cmd;
    pending_result = result;
    return 0;
}

static void host_path(char *out, int size, const char *path)
{
    while (*path == '/' || *path == '\\')
        path++;
    snprintf(out, size, "%smc0/%s", hyb_base_dir(), path);
}

static void ensure_root(void)
{
    char root[320];
    snprintf(root, sizeof root, "%smc0", hyb_base_dir());
    sceIoMkdir(root, 0777);
}

/* sceMc2GetInfoAsync(socket, info): info[0] card type (2 = PS2 card), [1] formatted, [2] free KB */
int FUN_005136f8(unsigned long long socket, int *info)
{
    ensure_root();
    if (info) {
        info[0] = 2;
        info[1] = 1;
        info[2] = 8000;
    }
    return finish(2, 0);
}

/* sceMc2FormatAsync */
int FUN_00513598(int socket) { ensure_root(); return finish(3, 0); }

/* sceMc2SearchFileAsync(socket, path, dirParam): the file size at +0x10 (h_memcard.c reads it from there) */
int FUN_005137b8(int socket, const char *path, unsigned char *param)
{
    char p[320];
    SceIoStat st;
    host_path(p, sizeof p, path);
    memset(&st, 0, sizeof st);
    if (sceIoGetstat(p, &st) < 0)
        return finish(0xe, MC_ERR(ENOENT_));
    if (param) {
        memset(param, 0, 0x14);
        *(unsigned *)(param + 0x10) = (unsigned)st.st_size;
    }
    return finish(0xe, 0);
}

/* sceMc2ReadFileAsync(socket, path, buffer, offset, size): result = bytes read */
int FUN_00513968(int socket, const char *path, void *buffer, int offset, int size)
{
    char p[320];
    host_path(p, sizeof p, path);
    SceUID fd = sceIoOpen(p, PSP_O_RDONLY, 0);
    if (fd < 0)
        return finish(5, MC_ERR(ENOENT_));
    int n = sceIoLseek(fd, offset, PSP_SEEK_SET) == offset ? sceIoRead(fd, buffer, size) : -1;
    sceIoClose(fd);
    hyb_log("mc read %s %d -> %d\n", path, size, n);
    return finish(5, n < 0 ? MC_ERR(ENOENT_) : n);
}

/* sceMc2WriteFileAsync(socket, path, data, offset, size): creates the file; result = bytes written */
int FUN_00513cc8(int socket, const char *path, const void *data, int offset, unsigned size)
{
    char p[320];
    host_path(p, sizeof p, path);
    write_begin();
    SceUID fd = sceIoOpen(p, PSP_O_WRONLY | PSP_O_CREAT, 0777);
    if (fd < 0) {
        write_end();
        return finish(6, MC_ERR(ENOSPC_));
    }
    int n = sceIoLseek(fd, offset, PSP_SEEK_SET) == offset ? sceIoWrite(fd, data, size) : -1;
    sceIoClose(fd);
    write_end();
    hyb_log("mc write %s %u -> %d\n", path, size, n);
    return finish(6, n != (int)size ? MC_ERR(ENOSPC_) : n);
}

/* sceMc2CreateFileAsync (retail 00513de8: command 7, attributes 0x8417 = a file; mkdir uses 0x8427): makes an empty file.
   StepSave goes on to the write when the file exists, so the old save stays until it is written over. */
int FUN_00513de8(int socket, const char *path)
{
    char p[320];
    SceIoStat st;
    host_path(p, sizeof p, path);
    if (sceIoGetstat(p, &st) >= 0)
        return finish(7, MC_ERR(EEXIST_));
    SceUID fd = sceIoOpen(p, PSP_O_WRONLY | PSP_O_CREAT, 0777);
    if (fd < 0)
        return finish(7, MC_ERR(ENOSPC_));
    sceIoClose(fd);
    return finish(7, 0);
}

/* sceMc2MkdirAsync */
int FUN_005140f8(int socket, const char *path)
{
    char p[320];
    SceIoStat st;
    ensure_root();
    host_path(p, sizeof p, path);
    if (sceIoGetstat(p, &st) >= 0)
        return finish(0xb, MC_ERR(EEXIST_));
    return finish(0xb, sceIoMkdir(p, 0777) < 0 ? MC_ERR(ENOSPC_) : 0);
}

/* sceMc2CheckAsync(&cmd, &result): -1 nothing pending, 1 a request finished (reported once) */
int FUN_00514900(int *cmd, int *result)
{
    if (!pending_cmd)
        return -1;
    if (cmd)
        *cmd = pending_cmd;
    if (result)
        *result = pending_result;
    pending_cmd = 0;
    return 1;
}
