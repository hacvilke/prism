#ifndef PRISM_WIN32_SHIM_DIRECT_H
#define PRISM_WIN32_SHIM_DIRECT_H
/* declaration-only stand-in for <direct.h>: the type-check needs the prototype
   of _mkdir() and nothing else. */
#ifdef __cplusplus
extern "C" {
#endif
int _mkdir(const char *_Path);
#ifdef __cplusplus
}
#endif
#endif
