/*
 * The Win32 pieces the game's own glue (the src folder) uses beyond the toolkit's compat layer, for macOS and other POSIX
 * hosts. Included by src/posix/windows.h after the toolkit's win32_compat.h.
 *
 * Paths: the glue builds Windows paths ("%s\\settings.ini"). Here they stay Windows-style inside the game, and every
 * file function below (fopen included) turns '\' into '/' on the way out. GetModuleFileNameA hands back the exe's path
 * with '\', so code that looks for the last '\' finds the folder as it does on Windows.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sched.h>

#ifdef __cplusplus
extern "C" {
#endif

/* __declspec(thread) must stay thread-local (clang drops it silently off Windows), dllexport just keeps the symbol. */
#define __declspec(x) MVC2_DECLSPEC_##x
#define MVC2_DECLSPEC_thread __thread
#define MVC2_DECLSPEC_dllexport __attribute__((used, visibility("default")))

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#endif
#ifndef FILE_ATTRIBUTE_DIRECTORY
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#endif
#ifndef FILE_ATTRIBUTE_NORMAL
#define FILE_ATTRIBUTE_NORMAL 0x80u
#endif
#ifndef FILE_FLAG_SEQUENTIAL_SCAN
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#endif
#define MOVEFILE_REPLACE_EXISTING 0x1u
#define MOVEFILE_WRITE_THROUGH    0x8u
#define _TRUNCATE ((size_t)-1)

typedef uint64_t DWORD64;
typedef long long __int64;

/* Paths: '\' -> '/' into a caller's buffer (or a thread-local one when out is NULL). */
const char *mvc2_host_path(const char *path, char *out, size_t n);

FILE *mvc2_fopen(const char *path, const char *mode);
#define fopen mvc2_fopen
int mvc2_remove(const char *path);
#define remove mvc2_remove

DWORD GetFileAttributesA(const char *path);
BOOL  CreateDirectoryA(const char *path, void *sa);
BOOL  MoveFileExA(const char *from, const char *to, DWORD flags);
BOOL  DeleteFileA(const char *path);
BOOL  SetCurrentDirectoryA(const char *path);
DWORD GetModuleFileNameA(void *module, char *out, DWORD n);
DWORD GetEnvironmentVariableA(const char *name, char *out, DWORD n);
BOOL  SetEnvironmentVariableA(const char *name, const char *value);
int   _putenv_s(const char *name, const char *value);
extern char **environ;
#define _environ environ
/* The command line, as the MSVC CRT's __argc/__argv (set by main.c). */
extern int __argc;
extern char **__argv;

/* settings.ini: the Win32 profile functions over a plain INI file. */
UINT  GetPrivateProfileIntA(const char *sec, const char *key, int def, const char *file);
DWORD GetPrivateProfileStringA(const char *sec, const char *key, const char *def, char *out, DWORD n, const char *file);
BOOL  WritePrivateProfileStringA(const char *sec, const char *key, const char *value, const char *file);

#define _atoi64(s) strtoll((s), NULL, 10)
#define YieldProcessor() sched_yield()
#ifndef MB_ICONERROR
#define MB_ICONERROR 0x10u
#endif

#ifdef __cplusplus
}
#endif
