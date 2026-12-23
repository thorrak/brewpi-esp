#pragma once
// ESPEepromAccess.h includes this before its helpers, so the redirections below
// cover those helpers and the production code that includes them.
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <unistd.h>

namespace SettingsIO {
enum class Step { None, Open, Allocate, Write, Flush, Sync, Close, Rename };
extern Step fail;
extern std::function<void()> observe; // Runs before and after every step.

FILE* open(const char* path, const char* mode);
void* allocate(size_t size);
size_t write(const void* data, size_t size, size_t count, FILE* file);
int flush(FILE* file);
int sync(int descriptor);
int close(FILE* file);
int move(const char* from, const char* to);
}

#ifndef SETTINGS_TEST
#undef fopen
#undef malloc
#undef fwrite
#undef fflush
#undef fsync
#undef fclose
#undef rename
#define fopen SettingsIO::open
#define malloc SettingsIO::allocate
#define fwrite SettingsIO::write
#define fflush SettingsIO::flush
#define fsync SettingsIO::sync
#define fclose SettingsIO::close
#define rename SettingsIO::move
#endif
