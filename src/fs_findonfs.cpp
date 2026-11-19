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

#include "fs_findonfs.hpp"

#include "branches.hpp"
#include "errno.hpp"
#include "fs_fstat.hpp"
#include "fs_is_same_file.hpp"
#include "fs_path.hpp"


static
int
_findonfs(const Branches::Ptr &branches_,
          const fs::path      &fusepath_,
          const int            fd_,
          fs::path            *basepath_,
          struct stat         *st_)
{
  int rv;

  rv = fs::fstat(fd_,st_);
  if(rv < 0)
    return rv;

  if(fs::is_same_file(*basepath_ / fusepath_,*st_) == 1)
    return 0;

  for(const auto &branch : *branches_)
    {
      if(fs::is_same_file(branch.path / fusepath_,*st_) != 1)
        continue;

      *basepath_ = branch.path;

      return 0;
    }

  return -ENOENT;
}


int
fs::findonfs(const Branches::Ptr &branches_,
             const fs::path      &fusepath_,
             const int            fd_,
             fs::path            *basepath_,
             struct stat         *fd_st_)
{
  return ::_findonfs(branches_,fusepath_,fd_,basepath_,fd_st_);
}
