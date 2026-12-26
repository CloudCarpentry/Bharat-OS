#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const struct {
    int number;
    const char *text;
} g_errors[] = {
    {0, "Success"},
    {EPERM, "Operation not permitted"},
    {ENOENT, "No such file or directory"},
    {EINTR, "Interrupted system call"},
    {EIO, "Input/output error"},
    {EBADF, "Bad file descriptor"},
    {EAGAIN, "Resource temporarily unavailable"},
    {ENOMEM, "Cannot allocate memory"},
    {EACCES, "Permission denied"},
    {EFAULT, "Bad address"},
    {EBUSY, "Device or resource busy"},
    {EEXIST, "File exists"},
    {EINVAL, "Invalid argument"},
    {ENOSPC, "No space left on device"},
    {EPIPE, "Broken pipe"},
    {EDOM, "Numerical argument out of domain"},
    {ERANGE, "Numerical result out of range"},
    {ENOSYS, "Function not implemented"},
    {EOVERFLOW, "Value too large for defined data type"},
    {ETIMEDOUT, "Connection timed out"},
};

char *strerror(int number) {
    static char unknown[] = "Unknown error";
    for (size_t i = 0; i < sizeof(g_errors) / sizeof(g_errors[0]); ++i) {
        if (g_errors[i].number == number) return (char *)(uintptr_t)g_errors[i].text;
    }
    return unknown;
}
