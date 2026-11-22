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

#include "config.hpp"
#include "errno.hpp"
#include "fileinfo.hpp"
#include "fs_close.hpp"
#include "fs_dup2.hpp"
#include "fs_movefile_and_open.hpp"
#include "fs_pwrite.hpp"
#include "fs_pwriten.hpp"
#include "ioprio.hpp"
#include "state.hpp"

#include "scope_guard/scope_guard.hpp"

#include "fuse.h"

#include <mutex>
#include <shared_mutex>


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

static
int
_move_and_pwrite(const char   *buf_,
                 const size_t  count_,
                 const off_t   offset_,
                 FileInfo     *fi_,
                 int           err_)
{
  int err;
  ssize_t rv;

  if(cfg.moveonenospc.enabled == false)
    return err_;

  rv = fs::movefile_and_open_as_root(cfg.moveonenospc.policy,
                                     cfg.branches,
                                     fi_->branch.path,
                                     fi_->fusepath,
                                     fi_->fd);
  if(rv < 0)
    return err_;

  err = fs::dup2(rv,fi_->fd);
  fs::close(rv);
  if(err < 0)
    return err_;

  return fs::pwrite(fi_->fd,buf_,count_,offset_);
}

static
int
_move_and_pwriten(char const    *buf_,
                  size_t const   count_,
                  off_t const    offset_,
                  FileInfo      *fi_,
                  ssize_t const  err_,
                  ssize_t const  written_,
                  bool const     short_ok_)
{
  int err;
  ssize_t rv;

  if(cfg.moveonenospc.enabled == false)
    return ::_written_or_err(written_,err_,short_ok_);

  rv = fs::movefile_and_open_as_root(cfg.moveonenospc.policy,
                                     cfg.branches,
                                     fi_->branch.path,
                                     fi_->fusepath,
                                     fi_->fd);
  if(rv < 0)
    return ::_written_or_err(written_,err_,short_ok_);

  err = fs::dup2(rv,fi_->fd);
  fs::close(rv);
  if(err < 0)
    return ::_written_or_err(written_,err_,short_ok_);

  rv = fs::pwriten(fi_->fd,
                   buf_ + written_,
                   count_ - written_,
                   offset_ + written_,
                   &err);
  if(err < 0)
    return ::_written_or_err(written_ + rv,err,short_ok_);

  return (written_ + rv);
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

  // Concurrent writes can only happen if:
  // 1) writeback-cache is enabled and using page caching
  // 2) parallel_direct_writes is enabled and file has
  // `direct_io=true`

  ssize_t rv;
  const bool short_ok = not ffi_->writepage;

  // Writeback must complete or fail regardless of the handle's cache
  // mode. A direct handle therefore takes the full-write path whenever
  // this request is a kernel page-cache flush rather than an application
  // write, for which a positive short count remains valid.
  if(fi->direct_io && !ffi_->writepage)
    {
      {
        std::shared_lock<std::shared_mutex> slk(fi->mutex);
        rv = fs::pwrite(fi->fd,buf_,count_,offset_);
      }

      if(not ::_out_of_space(rv))
        return rv;

      std::unique_lock<std::shared_mutex> ulk(fi->mutex);
      // Re-check under exclusive lock: another writer may have
      // already moved the file and retired. If so the pwrite should
      // now succeed without our own move call.
      rv = fs::pwrite(fi->fd,buf_,count_,offset_);
      if(::_out_of_space(rv))
        rv = ::_move_and_pwrite(buf_,count_,offset_,fi,rv);
      return rv;
    }
  else
    {
      int err;
      ssize_t written;

      {
        std::shared_lock<std::shared_mutex> slk(fi->mutex);
        written = fs::pwriten(fi->fd,buf_,count_,offset_,&err);
      }

      if(err == 0)
        return written;
      if(not ::_out_of_space(err))
        return ::_written_or_err(written,err,short_ok);

      std::unique_lock<std::shared_mutex> ulk(fi->mutex);
      // Re-check the remaining suffix under exclusive lock as another move
      // may have already run. Replaying a written prefix would duplicate
      // data on O_APPEND handles.
      written += fs::pwriten(fi->fd,
                             buf_ + written,
                             count_ - written,
                             offset_ + written,
                             &err);
      if(err == 0)
        return written;
      if(not ::_out_of_space(err))
        return ::_written_or_err(written,err,short_ok);

      return ::_move_and_pwriten(buf_,count_,offset_,fi,err,written,short_ok);
    }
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
