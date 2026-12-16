#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "Output.h"

#define OUTPUT_MAX_SIZE (1024u * 1024u)

static _Thread_local char *g_output;
static _Thread_local size_t g_length;
static _Thread_local size_t g_capacity;
static _Thread_local int g_active;

int __real_vprintf(const char *format, va_list args);
int __real_puts(const char *text);
int __real_putchar(int character);

static int append_output(const char *data, size_t length)
{
    size_t needed;
    size_t capacity;
    char *replacement;

    if (!g_active || length > OUTPUT_MAX_SIZE - g_length)
        return 0;

    needed = g_length + length + 1;
    if (needed > g_capacity)
    {
        capacity = g_capacity ? g_capacity : 4096u;
        while (capacity < needed)
        {
            if (capacity >= OUTPUT_MAX_SIZE + 1u)
                return 0;
            capacity *= 2u;
            if (capacity > OUTPUT_MAX_SIZE + 1u)
                capacity = OUTPUT_MAX_SIZE + 1u;
        }

        replacement = (char *)realloc(g_output, capacity);
        if (!replacement)
            return 0;

        g_output = replacement;
        g_capacity = capacity;
    }

    memcpy(g_output + g_length, data, length);
    g_length += length;
    g_output[g_length] = '\0';
    return 1;
}

void output_capture_begin(void)
{
    free(g_output);
    g_output = NULL;
    g_length = 0;
    g_capacity = 0;
    g_active = 1;
}

const char *output_capture_end(size_t *length)
{
    g_active = 0;
    if (length)
        *length = g_length;
    return g_output ? g_output : "";
}

void output_capture_discard(void)
{
    g_active = 0;
    free(g_output);
    g_output = NULL;
    g_length = 0;
    g_capacity = 0;
}

int __wrap_printf(const char *format, ...)
{
    va_list args;
    va_list copy;
    int required;
    char *temporary;
    int result;

    va_start(args, format);
    if (!g_active)
    {
        result = __real_vprintf(format, args);
        va_end(args);
        return result;
    }

    va_copy(copy, args);
    required = vsnprintf(NULL, 0, format, copy);
    va_end(copy);

    if (required < 0)
    {
        va_end(args);
        return required;
    }

    temporary = (char *)malloc((size_t)required + 1u);
    if (!temporary)
    {
        va_end(args);
        return -1;
    }

    (void)vsnprintf(temporary, (size_t)required + 1u, format, args);
    va_end(args);

    result = append_output(temporary, (size_t)required) ? required : -1;
    free(temporary);
    return result;
}

int __wrap_puts(const char *text)
{
    if (!g_active)
        return __real_puts(text);

    if (!append_output(text, strlen(text)) ||
        !append_output("\n", 1))
        return EOF;

    return 0;
}

int __wrap_putchar(int character)
{
    char value = (char)character;

    if (!g_active)
        return __real_putchar(character);

    return append_output(&value, 1) ? (unsigned char)value : EOF;
}
