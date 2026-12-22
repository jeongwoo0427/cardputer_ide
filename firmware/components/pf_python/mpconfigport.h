/*
 * MicroPython configuration for CardputerIDE Python apps (embed port).
 * Small on purpose: the platform has ~150 KB of RAM left with Wi-Fi on,
 * and the image must fit the partition M5Launcher gives it.
 */
#include <port/mpconfigport_common.h>

#define MICROPY_CONFIG_ROM_LEVEL            (MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES)

#define MICROPY_ENABLE_COMPILER             (1)
#define MICROPY_ENABLE_GC                   (1)
#define MICROPY_PY_GC                       (1)
#define MICROPY_FLOAT_IMPL                  (MICROPY_FLOAT_IMPL_FLOAT)
#define MICROPY_LONGINT_IMPL                (MICROPY_LONGINT_IMPL_LONGLONG)
#define MICROPY_PY_MATH                     (1)
#define MICROPY_PY_FRAMEBUF                 (1)   /* draw, then lcd.blit_buffer() */
/* random: randint/choice/uniform too, seeded from the hardware RNG on import */
#define MICROPY_PY_RANDOM                   (1)
#define MICROPY_PY_RANDOM_EXTRA_FUNCS       (1)
#define MICROPY_MODULE_BUILTIN_INIT         (1)
#ifdef ESP_PLATFORM
#include <stdint.h>
uint32_t esp_random(void);
#define MICROPY_PY_RANDOM_SEED_INIT_FUNC    (esp_random())
#else
#define MICROPY_PY_RANDOM_SEED_INIT_FUNC    (12345u)   /* the IDE's checker never runs code */
#endif

/* tracebacks with line numbers: the IDE marks the failing line */
#define MICROPY_ENABLE_SOURCE_LINE          (1)
#define MICROPY_ERROR_REPORTING             (MICROPY_ERROR_REPORTING_NORMAL)

/* Stop button: KeyboardInterrupt raised from another task */
#define MICROPY_KBD_EXCEPTION               (1)
#define MICROPY_ENABLE_SCHEDULER            (1)
#define MICROPY_STACK_CHECK                 (1)

#define MICROPY_PY_SYS                      (1)
#define MICROPY_PY_SYS_EXIT                 (1)
/* imports resolve inside the app bundle (pf_python.c: mp_import_stat) */
#define MICROPY_ENABLE_EXTERNAL_IMPORT      (1)
#define MICROPY_READER_POSIX                (0)
#define MICROPY_READER_VFS                  (0)
#define MICROPY_HELPER_REPL                 (1)   /* the Python REPL: continuation lines, Tab completion */
#define MICROPY_REPL_AUTO_INDENT            (0)
#define MICROPY_CAN_OVERRIDE_BUILTINS       (1)   /* "_" holds the last REPL result */

/* Every ~1000 bytecodes: let the idle task run (task watchdog) */
void pf_python_vm_hook(void);
#define MICROPY_VM_HOOK_COUNT               (1000)
#define MICROPY_VM_HOOK_INIT                static unsigned int vm_hook_divisor = MICROPY_VM_HOOK_COUNT;
#define MICROPY_VM_HOOK_POLL                if (--vm_hook_divisor == 0) { \
                                                vm_hook_divisor = MICROPY_VM_HOOK_COUNT; \
                                                pf_python_vm_hook(); \
                                            }
#define MICROPY_VM_HOOK_LOOP                MICROPY_VM_HOOK_POLL
#define MICROPY_VM_HOOK_RETURN              MICROPY_VM_HOOK_POLL

/* No terminal input: Ctrl-C comes from the Stop button instead */
#define mp_hal_set_interrupt_char(c) ((void)(c))
#define MICROPY_HW_BOARD_NAME               "Cardputer ADV"
#define MICROPY_HW_MCU_NAME                 "ESP32-S3"
#define MICROPY_PY_SYS_PLATFORM             "cardputer"
/* Files: open() and os on the SD card. pf_python.c mounts os.VfsPosix('/sdcard') at
 * /sdcard and makes it the current directory; imports still come from the app bundle. */
#define MICROPY_PY_IO                       (1)
#define MICROPY_VFS                         (1)
#define MICROPY_VFS_POSIX                   (1)
#define MICROPY_ENABLE_FINALISER            (1)   /* files closed by the GC are flushed */
#define MICROPY_PY_OS                       (1)
#define MICROPY_PY_JSON                     (1)   /* json, and requests' .json() / json= */
#define MICROPY_PY_OS_STATVFS               (0)
#define MICROPY_PY_OS_UNAME                 (0)
#define MICROPY_PY_OS_URANDOM               (0)
#define mp_builtin_open_obj                 mp_vfs_open_obj
#include <errno.h>
#define MP_HAL_RETRY_SYSCALL(ret, syscall, raise) { \
        for (;;) { \
            ret = syscall; \
            if (ret == -1) { \
                int err = errno; \
                if (err == EINTR) { \
                    mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS); \
                    continue; \
                } \
                raise; \
            } \
            break; \
        } \
}
/* nlrxtensa.c's "j nlr_push_tail" cannot reach across -ffunction-sections
 * in a large image; setjmp/longjmp (ESP-IDF wraps longjmp for Xtensa
 * register windows) works anywhere. */
#define MICROPY_NLR_SETJMP                  (1)
