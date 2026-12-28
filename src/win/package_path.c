// A folder made by `bloodshot package` holds ffmpeg.exe and ffprobe.exe beside the film, but
// the standard library starts programs from PATH only. With an ffmpeg.exe beside this program,
// its folder goes first in this process's own PATH, which is also CreateProcess's order.
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

enum { WideMax = 32768 }; // the most characters in a path or a variable

__attribute__((constructor)) static void find_packaged_tools(void) {
  wchar_t *text = malloc(3u * WideMax * sizeof *text);
  if (!text) return;
  wchar_t *tool = text + WideMax, *joined = tool + WideMax;
  DWORD n = GetModuleFileNameW(NULL, text, WideMax);
  wchar_t *slash = n && n < WideMax ? wcsrchr(text, L'\\') : NULL;
  if (slash) {
    *slash = 0;
    if (swprintf(tool, WideMax, L"%ls\\ffmpeg.exe", text) > 0 &&
        GetFileAttributesW(tool) != INVALID_FILE_ATTRIBUTES) {
      const wchar_t *path = _wgetenv(L"PATH");
      if (swprintf(joined, WideMax, L"%ls;%ls", text, path ? path : L"") > 0)
        _wputenv_s(L"PATH", joined);
    }
  }
  free(text);
}
