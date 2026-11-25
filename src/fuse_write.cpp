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

#include "fuse_write.hpp"

#include "errno.hpp"
#include "fileinfo.hpp"
#include "fs_pwrite.hpp"
#include "fs_pwriten.hpp"
#include "ioprio.hpp"
#include "moveonenospc.hpp"
#include "state.hpp"

#include "scope_guard/scope_guard.hpp"

#include "fuse.h"


static
bool
_out_of_space(const ssize_t err_)
{
  return ((err_ == -ENOSPC) ||
          (err_ == -EDQUOT));
}

// Bytes already written stay written. Report them as a short write,
// as a local filesystem does, rather than the error: a caller that
// retries the whole buffer would write them twice.
//
// Not for writes the kernel issues to flush its page cache (writeback
// cache, dirty mmap pages). It ignores the size in the reply and
// drops the pages, so a short count would lose the rest and hide the
// error. Only the error reaches fsync, msync and close.
static
ssize_t
_written_or_err(const ssize_t written_,
                const ssize_t err_,
                const bool    short_ok_)
{
  return (((written_ > 0) && short_ok_) ? written_ : err_);
}

// Runs attempt_, which writes what hasn't landed yet and returns its
// error, with fi_'s group lock shared. If it runs out of space and a
// move could help, retries with the lock exclusive, as another handle
// may have completed the move while this one waited, then relocates the
// file and tries once more.
template<typename AttemptFn>
static
void
_write_or_relocate(FileInfo  *fi_,
                   AttemptFn  attempt_)
{
  ssize_t err;

  {
    auto slk = fi_->lock_for_change();
    err = attempt_();
  }

  if(not ::_out_of_space(err))
    return;

  auto ulk = moveonenospc::lock_for_move(fi_);
  if(not ulk.owns_lock())
    return;

  if(::_out_of_space(attempt_()) && (moveonenospc::relocate(fi_) == 0))
    attempt_();
}

// When in direct_io mode write's return value should match that of
// the operation.
// 0 on EOF
// N bytes written (short writes included)
// -errno on error
// See libfuse/include/fuse.h for more details
// When not in direct_io mode write's return value is more complex.
// 0 or less than `count` on EOF
// `count` on non-errors
// -errno on error
// See libfuse/include/fuse.h for more details

static
int
_write(const fuse_req_ctx_t   *ctx_,
       const fuse_file_info_t *ffi_,
       const char             *buf_,
       const size_t            count_,
       const off_t             offset_)
{
  FileInfo *fi;

  fi = state.get_fi(ctx_,ffi_->fh);
  if(not fi)
    return -EBADF;

  // Writeback must complete or fail regardless of the handle's cache
  // mode. A direct handle therefore takes the full-write path whenever
  // this request is a kernel page-cache flush rather than an application
  // write, for which a positive short count remains valid.
  if(fi->direct_io && !ffi_->writepage)
    {
      ssize_t rv;

      ::_write_or_relocate(fi,
                           [&]()
                           {
                             rv = fs::pwrite(fi->fd,buf_,count_,offset_);
                             return rv;
                           });

      return rv;
    }

  int err;
  ssize_t written = 0;
  const bool short_ok = not ffi_->writepage;

  // Each attempt writes only the suffix which hasn't landed yet:
  // replaying a written prefix would duplicate it on O_APPEND handles.
  ::_write_or_relocate(fi,
                       [&]()
                       {
                         written += fs::pwriten(fi->fd,
                                                buf_ + written,
                                                count_ - written,
                                                offset_ + written,
                                                &err);
                         return err;
                       });

  if(err == 0)
    return written;

  return ::_written_or_err(written,err,short_ok);
}

int
FUSE::write(const fuse_req_ctx_t   *ctx_,
            const fuse_file_info_t *ffi_,
            const char             *buf_,
            size_t                  count_,
            off_t                   offset_)
{
  ioprio::SetFrom iop(ctx_->pid);
  int rv;

  rv = ::_write(ctx_,ffi_,buf_,count_,offset_);

  // Linux writeback completion ignores a short reply's byte count. The
  // full-write path above should make this unreachable except for a
  // no-progress write without an error; never acknowledge a partial page.
  if(ffi_->writepage && (rv >= 0) && ((size_t)rv < count_))
    return -EIO;

  return rv;
}

int
FUSE::write_null(const fuse_req_ctx_t   *ctx_,
                 const fuse_file_info_t *ffi_,
                 const char             *buf_,
                 size_t                  count_,
                 off_t                   offset_)
{
  return count_;
}
