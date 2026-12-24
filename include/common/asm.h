#pragma once

#define ASM_FUNC_BEGIN(name) \
    .global name;            \
    .type name, %function;   \
name:

#define ASM_FUNC_END(name) .size name, .- name

#define EXPORT(symbol) \
    .global symbol;    \
symbol:
