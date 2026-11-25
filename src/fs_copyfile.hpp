/*
  ISC License

  Copyright (c) 2026, Antonio SJ Musumeci <trapexit@spawn.link>

  Permission to use, copy, modify, and/or distribute this software for any
  purpose with or without fee is hereby granted, provided that the above
  copyright notice and this permission notice appear in all copies.

  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#pragma once

#include "base_types.h"
#include "fs_path.hpp"

#include <sys/stat.h>

#include <string>

#define FS_COPYFILE_NONE (0)
#define FS_COPYFILE_CLEANUP_FAILURE (1 << 0)

namespace fs
{
  struct CopyFileFlags
  {
    int cleanup_failure:1;
  };

  // A copy at a temporary name beside its destination. While fd is
  // open it pins the copied object, whatever its name. src_st is the
  // source as it was when copied.
  struct StagedCopy
  {
    int fd = -1;
    std::string path;
    struct stat src_st = {};
  };

  s64
  copyfile(const int          src_fd,
           const struct stat &src_st,
           const int          dst_fd);

  // Copy src_fd to a temporary name beside dst_filepath, retrying
  // while the source changes during the copy. On success the caller
  // owns staged->fd and must publish or unlink staged->path. On
  // failure the temporary is removed when cleanup_failure is set.
  s64
  copyfile_stage(const int        src_fd,
                 const fs::path  &dst_filepath,
                 const bool       cleanup_failure,
                 StagedCopy      *staged);

  // Give a staged copy its final name, never replacing an existing
  // entry. The staged descriptor stays open.
  int
  copyfile_publish(const StagedCopy &staged,
                   const fs::path   &dst_filepath);

  s64
  copyfile(const int            src_fd,
           const fs::path      &dst_filepath,
           const CopyFileFlags &flags);

  s64
  copyfile(const fs::path      &src_filepath,
           const fs::path      &dst_filepath,
           const CopyFileFlags &flags);
}
