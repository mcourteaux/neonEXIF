/* mappedfile.c -- cross-platform wrapper for memory mapped files
 *
 * Copyright (C) 2008-2009 Benjamin Kramer
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would be
 *    appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 *
 */

#include "neonexif/mappedfile.hpp"

#if defined(unix) || defined(__unix__) || defined(__unix) || defined(__MACH__)
#include <unistd.h>
#ifndef HAVE_MMAP
#if _POSIX_VERSION >= 199506L
#define HAVE_MMAP 1
#endif /* _POSIX_VERSION */
#endif /* HAVE_MMAP */
#endif

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif HAVE_MMAP
#include <fcntl.h>
#include <sys/types.h>
#include <sys/mman.h>
#else /* !_WIN32 && !HAVE_MMAP */
#include <stdlib.h>
#include <stdio.h>
#endif /* !_WIN32 && !HAVE_MMAP */

/* returns NULL on failure. `path` is UTF-8. */
char *map_file(std::string_view path, size_t *length)
{
  char *data = NULL;
  size_t size = 0;

#ifdef _WIN32
  /* UTF-8 to UTF-16 for CreateFileW: in a stack buffer, or on the heap for a
   * path that does not fit it. */
  wchar_t stack_buf[1024];
  wchar_t *wpath = stack_buf;
  const int needed = MultiByteToWideChar(CP_UTF8, 0, path.data(), (int)path.size(), NULL, 0);
  if (path.size() > 0 && needed <= 0)
    return NULL;
  if (needed + 1 > (int)(sizeof(stack_buf) / sizeof(stack_buf[0])))
    wpath = (wchar_t *)malloc((size_t)(needed + 1) * sizeof(wchar_t));
  if (!wpath)
    return NULL;
  MultiByteToWideChar(CP_UTF8, 0, path.data(), (int)path.size(), wpath, needed);
  wpath[needed] = 0;

  HANDLE hMap;
  LARGE_INTEGER fsize;
  HANDLE hFile = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (wpath != stack_buf)
    free(wpath);
  if (hFile == INVALID_HANDLE_VALUE)
    return NULL;

  if (!GetFileSizeEx(hFile, &fsize) || fsize.QuadPart == 0)
    goto fail;
  size = (size_t)fsize.QuadPart;

  hMap = CreateFileMappingW(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
  if (!hMap)
    goto fail;

  data = (char *)MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, size);

  /* We can call CloseHandle here, but it will not be closed until
   * we unmap the view */
  CloseHandle(hMap);
fail:
  CloseHandle(hFile);

#else
  /* open() wants a NUL-terminated path. */
  char stack_buf[1024];
  char *cpath = stack_buf;
  if (path.size() + 1 > sizeof(stack_buf))
    cpath = (char *)malloc(path.size() + 1);
  if (!cpath)
    return NULL;
  memcpy(cpath, path.data(), path.size());
  cpath[path.size()] = 0;

#if HAVE_MMAP
  int fd = open(cpath, O_RDONLY);
  if (cpath != stack_buf)
    free(cpath);
  if (fd < 0)
    return NULL;

  /* lseek returns the offset from the beginning of the file */
  size = lseek(fd, 0, SEEK_END);
  if (size <= 0)
    goto fail;

  /* we don't need to lseek again as mmap ignores the offset */
  data = (char *)mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED)
    data = NULL;
fail:
  close(fd);

#else  /* !HAVE_MMAP */
  FILE *fd = fopen(cpath, "rb");
  if (cpath != stack_buf)
    free(cpath);
  if (!fd)
    return NULL;

  fseek(fd, 0, SEEK_END);
  size = ftell(fd); /* returns the size of the file */
  if (size <= 0)
    goto fail;

  rewind(fd);
  data = (char *)malloc(size);
  if (!data)
    goto fail;

  /* only return the data if the read was successful */
  if (fread(data, size, 1, fd) != 1) {
    free(data);
    data = NULL;
  }

fail:
  fclose(fd);
#endif /* !HAVE_MMAP */
#endif /* !_WIN32 */

  if (length)
    *length = size;
  return data;
}

void unmap_file(char *data, size_t length)
{
  (void)length; /* supresses warning about unused parameters */
#ifdef _WIN32
  UnmapViewOfFile(data);
#elif HAVE_MMAP
  munmap(data, length);
#else  /* !_WIN32 && !HAVE_MMAP */
  free(data);
#endif /* !_WIN32 && !HAVE_MMAP */
}
