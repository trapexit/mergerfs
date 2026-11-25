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

#include <sys/stat.h>

namespace fs
{
  // Whether new_st_ describes another file than orig_st_, or the same
  // file with other contents or metadata. ctime catches attribute and
  // xattr changes, which leave size and mtime alone.
  static
  inline
  bool
  file_changed(const struct stat &orig_st_,
               const struct stat &new_st_)
  {
    return ((orig_st_.st_ino != new_st_.st_ino) ||
            (orig_st_.st_dev != new_st_.st_dev) ||
            (orig_st_.st_size != new_st_.st_size) ||
            (orig_st_.st_mtim.tv_sec != new_st_.st_mtim.tv_sec) ||
            (orig_st_.st_mtim.tv_nsec != new_st_.st_mtim.tv_nsec) ||
            (orig_st_.st_ctim.tv_sec != new_st_.st_ctim.tv_sec) ||
            (orig_st_.st_ctim.tv_nsec != new_st_.st_ctim.tv_nsec));
  }
}
