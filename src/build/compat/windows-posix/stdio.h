// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
// std::filesystem::path::c_str() is a wchar_t string on Windows; the shared code passes it to fopen, as POSIX allows. These overloads
// open it with _wfopen (the mode converted), so non-ASCII paths work too.
#pragma once
#include_next <stdio.h>
#ifdef __cplusplus
#include <wchar.h>
inline FILE* fopen(const wchar_t* path, const char* mode) {
  wchar_t wide[16] = {};
  for (int i = 0; i < 15 && mode[i]; ++i) wide[i] = wchar_t(static_cast<unsigned char>(mode[i]));
  return _wfopen(path, wide);
}
namespace std { using ::fopen; }
#endif
