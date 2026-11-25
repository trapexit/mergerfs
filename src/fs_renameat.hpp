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

#include "to_neg_errno.hpp"

#include <string>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif


namespace fs
{
  static
  inline
  int
  renameat(const int   olddirfd_,
           const char *oldpath_,
           const int   newdirfd_,
           const char *newpath_)
  {
    int rv;

    rv = ::renameat(olddirfd_,oldpath_,newdirfd_,newpath_);

    return ::to_neg_errno(rv);
  }

  static
  inline
  int
  renameat(const int          olddirfd_,
           const std::string &oldpath_,
           const int          newdirfd_,
           const std::string &newpath_)
  {
    return fs::renameat(olddirfd_,
                        oldpath_.c_str(),
                        newdirfd_,
                        newpath_.c_str());
  }

  // Fail with EEXIST rather than replace an existing `newpath_`. A
  // check followed by plain renameat() would still replace a file
  // created between those operations, so unsupported filesystems and
  // kernels must reject the operation instead of risking data loss.
  static
  inline
  int
  renameat_noreplace(const int          olddirfd_,
                     const std::string &oldpath_,
                     const int          newdirfd_,
                     const std::string &newpath_)
  {
#if defined SYS_renameat2
    const int rv = ::syscall(SYS_renameat2,
                             olddirfd_,
                             oldpath_.c_str(),
                             newdirfd_,
                             newpath_.c_str(),
                             RENAME_NOREPLACE);
    const int err = ::to_neg_errno(rv);
    if((err == -EINVAL) || (err == -ENOSYS))
      return -EOPNOTSUPP;
    return err;
#else
    return -EOPNOTSUPP;
#endif
  }
}
