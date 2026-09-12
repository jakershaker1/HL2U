#include "dlfcn.h"

// See compat/dlfcn.h: the Wii U build is one statically-linked RPX, so
// runtime module loading has no meaning here. Interfaces are resolved
// through Source's own static InterfaceReg list instead.

extern "C" {

void *dlopen(const char *, int)
{
	return nullptr;
}

int dlclose(void *)
{
	return 0;
}

void *dlsym(void *, const char *)
{
	return nullptr;
}

char *dlerror(void)
{
	return const_cast<char *>("dynamic module loading is unavailable: the Wii U build is statically linked");
}

}
