#include <common/kprintf.h>
#include <common/lock.h>
#include <common/types.h>
#include <drivers/uart.h>

static struct spin_lock console_lock;

void console_init(void)
{
    spin_lock_init(&console_lock);
}

static int emit_char(char ch)
{
    uart_putc(ch);
    return 1;
}

static int emit_padding(char ch, int count)
{
    int written = 0;

    while (count-- > 0) {
        written += emit_char(ch);
    }
    return written;
}

static int emit_number(u64 value, unsigned int base, bool upper, bool negative,
                       const char *prefix, int width, bool zero_pad, bool left)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char buffer[32];
    char prefix_buffer[4];
    int prefix_length = 0;
    int length = 0;
    int digits_length;
    int padding;
    int written = 0;

    if (prefix != NULL) {
        while (prefix[prefix_length] != '\0' && prefix_length < 3) {
            prefix_buffer[prefix_length] = prefix[prefix_length];
            prefix_length++;
        }
    }
    if (negative) {
        prefix_buffer[0] = '-';
        prefix_length = 1;
    }

    do {
        buffer[length++] = digits[value % base];
        value /= base;
    } while (value != 0);

    digits_length = prefix_length + length;
    padding = width > digits_length ? width - digits_length : 0;

    if (!left && !zero_pad) {
        written += emit_padding(' ', padding);
    }
    for (int i = 0; i < prefix_length; i++) {
        written += emit_char(prefix_buffer[i]);
    }
    if (!left && zero_pad) {
        written += emit_padding('0', padding);
    }
    while (length > 0) {
        written += emit_char(buffer[--length]);
    }
    if (left) {
        written += emit_padding(' ', padding);
    }

    return written;
}

int vkprintf(const char *fmt, va_list args)
{
    u64 flags = spin_lock_irqsave(&console_lock);
    int written = 0;

    while (*fmt != '\0') {
        bool left = false;
        bool zero_pad = false;
        int width = 0;
        unsigned int long_count = 0;
        bool size_modifier = false;
        char spec;

        if (*fmt != '%') {
            written += emit_char(*fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '\0') {
            break;
        }
        if (*fmt == '%') {
            written += emit_char('%');
            fmt++;
            continue;
        }

        while (*fmt == '-' || *fmt == '0') {
            if (*fmt == '-') {
                left = true;
            } else {
                zero_pad = true;
            }
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        while (*fmt == 'l') {
            long_count++;
            fmt++;
        }
        if (*fmt == 'z') {
            size_modifier = true;
            fmt++;
        }

        spec = *fmt;
        if (spec == '\0') {
            break;
        }
        fmt++;

        if (zero_pad && left) {
            zero_pad = false;
        }

        switch (spec) {
        case 'c': {
            char ch = (char)va_arg(args, int);
            written += emit_char(ch);
            break;
        }
        case 's': {
            const char *str = va_arg(args, const char *);
            int length = 0;
            int padding;

            if (str == NULL) {
                str = "(null)";
            }
            while (str[length] != '\0') {
                length++;
            }
            padding = width > length ? width - length : 0;
            if (!left) {
                written += emit_padding(' ', padding);
            }
            for (int i = 0; i < length; i++) {
                written += emit_char(str[i]);
            }
            if (left) {
                written += emit_padding(' ', padding);
            }
            break;
        }
        case 'd':
        case 'i': {
            s64 value;
            u64 magnitude;
            bool negative;

            if (long_count > 0) {
                value = va_arg(args, s64);
            } else if (size_modifier) {
                value = (s32)va_arg(args, size_t);
            } else {
                value = (s32)va_arg(args, int);
            }
            negative = value < 0;
            magnitude = negative ? (u64)(0 - (u64)value) : (u64)value;
            written += emit_number(magnitude, 10, false, negative, NULL,
                                   width, zero_pad, left);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            u64 value;
            unsigned int base = spec == 'u' ? 10U : 16U;
            bool upper = spec == 'X';

            if (long_count > 0) {
                value = va_arg(args, u64);
            } else if (size_modifier) {
                value = va_arg(args, size_t);
            } else {
                value = va_arg(args, u32);
            }
            written += emit_number(value, base, upper, false, NULL,
                                   width, zero_pad, left);
            break;
        }
        case 'p': {
            u64 value = (u64)(uintptr_t)va_arg(args, void *);
            written += emit_number(value, 16, false, false, "0x",
                                   width > 0 ? width : 18, true, left);
            break;
        }
        default:
            written += emit_char('%');
            written += emit_char(spec);
            break;
        }
    }

    spin_unlock_irqrestore(&console_lock, flags);
    return written;
}

void console_write(const char *buf, size_t len)
{
    u64 flags = spin_lock_irqsave(&console_lock);

    for (size_t i = 0; i < len; i++) {
        uart_putc(buf[i]);
    }
    spin_unlock_irqrestore(&console_lock, flags);
}

int kprintf(const char *fmt, ...)
{
    va_list args;
    int written;

    va_start(args, fmt);
    written = vkprintf(fmt, args);
    va_end(args);
    return written;
}

int printf(const char *fmt, ...)
{
    va_list args;
    int written;

    va_start(args, fmt);
    written = vkprintf(fmt, args);
    va_end(args);
    return written;
}
