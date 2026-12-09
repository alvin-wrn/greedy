#ifndef GR_SHADER_H
#define GR_SHADER_H

/* HLSL to bytecode with the compiler that ships with Windows (d3dcompiler_47.dll), loaded when first
   needed. The bytecode is kept by whoever asked, so a new device needs no second compilation. */

#include "base/gr_base.h"

typedef struct GrBytecode { void* data; size_t size; } GrBytecode;

bool gr_shader_compile(const char* src, const char* entry, const char* target, GrBytecode* out);
void gr_bytecode_free(GrBytecode* b);

#endif
