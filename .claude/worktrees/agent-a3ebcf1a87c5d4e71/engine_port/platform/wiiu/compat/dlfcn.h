#pragma once

// <dlfcn.h> for devkitPPC/newlib, which has none.
//
// Source loads its modules (engine, client, server, materialsystem, ...) as
// shared libraries and wires them together through CreateInterface. A Wii U
// homebrew title is a single statically-linked RPX, so there is nothing to
// dlopen: every module's InterfaceReg self-registers into one process-wide
// list at static-init time, and Sys_GetFactoryThis() already resolves any
// interface in the image.
//
// These entry points therefore report "not found" rather than pretending to
// load anything. Callers that try to pull in an external module fail
// visibly instead of silently receiving a broken handle.

#ifdef __cplusplus
extern "C" {
#endif

#define RTLD_NOW    0x00002
#define RTLD_LAZY   0x00001
#define RTLD_GLOBAL 0x00100
#define RTLD_LOCAL  0x00000
#define RTLD_NOLOAD 0x00004

void *dlopen(const char *file, int mode);
int dlclose(void *handle);
void *dlsym(void *handle, const char *name);
char *dlerror(void);

#ifdef __cplusplus
}
#endif
