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

#include "fuse_fsync.hpp"

#include "errno.hpp"
#include "fileinfo.hpp"
#include "fs_fdatasync.hpp"
#include "fs_fsync.hpp"
#include "state.hpp"
#include "to_neg_errno.hpp"

#include "fuse.h"

#include <string>
#include <vector>


static
int
_fsync(const int fd_,
       const int isdatasync_)
{
  int rv;

  rv = (isdatasync_ ?
        fs::fdatasync(fd_) :
        fs::fsync(fd_));

  return ::to_neg_errno(rv);
}

// In cases where the node was opened but unlinked there will be no
// path and no guarentee of a `fh`. It could always do the lookup but
// why bother if the kernel has provided it to us? The reason the
// function doesn't need to run within the visit lambda is because
// since the request is outstanding the kernel won't be releasing the
// node and therefore the entry will be valid over the lifetime of
// this function.
int
FUSE::fsync(const fuse_req_ctx_t *ctx_,
            cu64                  fh_,
            int                   isdatasync_)
{
  FileInfo *fi;

  fi = state.get_fi(ctx_,fh_);
  if(not fi)
    return -EBADF;

  // No group lock: a move makes its copy durable before removing the
  // original, so syncing either one is enough, and dup2 keeps fi->fd
  // valid across the switch.
  return ::_fsync(fi->fd,isdatasync_);
}
