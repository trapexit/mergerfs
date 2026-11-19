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

#include "fs_lstat.hpp"
#include "fs_path.hpp"
#include "to_neg_errno.hpp"

#include <string>

#include <sys/stat.h>
#include <unistd.h>


namespace fs
{
  // Whether a and b describe the same object.
  static
  inline
  bool
  same_inode(const struct stat &a_,
             const struct stat &b_)
  {
    return ((a_.st_dev == b_.st_dev) &&
            (a_.st_ino == b_.st_ino));
  }

  // Whether path names the object dev and ino identify, without
  // following a final symlink: 1 if it does, 0 if it names another
  // object, else lstat's negative errno. The name can change again
  // before the caller acts on the answer.
  static
  inline
  int
  is_same_file(const fs::path &path_,
               const dev_t     dev_,
               const ino_t     ino_)
  {
    int rv;
    struct stat st;

    rv = fs::lstat(path_,&st);
    if(rv < 0)
      return rv;

    return ((st.st_dev == dev_) &&
            (st.st_ino == ino_));
  }

  // As above, for the object st describes.
  static
  inline
  int
  is_same_file(const fs::path    &path_,
               const struct stat &st_)
  {
    return fs::is_same_file(path_,st_.st_dev,st_.st_ino);
  }

  static
  inline
  int
  is_same_file(const char *a_,
               const char *b_)
  {
    int rv_a;
    int rv_b;
    struct stat st_a;
    struct stat st_b;

    rv_a = ::lstat(a_,&st_a);
    rv_b = ::lstat(b_,&st_b);

    if(rv_a < 0 || rv_b < 0)
      return -errno;
    if(!fs::same_inode(st_a,st_b))
      return 0;

    return 1;
  }

  static
  inline
  int
  is_same_file(const std::string &a_,
               const std::string &b_)
  {
    return fs::is_same_file(a_.c_str(),
                            b_.c_str());
  }
}
