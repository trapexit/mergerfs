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

#include "fs_movefile.hpp"

#include "base_types.h"
#include "errno.hpp"
#include "fs_clonepath.hpp"
#include "fs_close.hpp"
#include "fs_copyfile.hpp"
#include "fs_file_unchanged.hpp"
#include "fs_findonfs.hpp"
#include "fs_fstat.hpp"
#include "fs_fsync.hpp"
#include "fs_getfl.hpp"
#include "fs_has_space.hpp"
#include "fs_is_same_file.hpp"
#include "fs_lstat.hpp"
#include "fs_open.hpp"
#include "fs_open_fd.hpp"
#include "fs_openat.hpp"
#include "fs_path.hpp"
#include "fs_stat.hpp"
#include "fs_unlink.hpp"
#include "policy.hpp"
#include "syslog.hpp"

#include "scope_guard/scope_guard.hpp"

#include <memory>
#include <string>
#include <vector>

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>


// Compare what path_ names now with the object fd_ pins, leaving fd_'s
// stat in *fd_st_. These checks reject races observed before unlink(2),
// but the subsequent name-based unlink cannot itself be made atomic
// with the lstat check.
static
int
_check_path_identity(const fs::path &path_,
                     const int       fd_,
                     struct stat    *fd_st_)
{
  int rv;

  rv = fs::fstat(fd_,fd_st_);
  if(rv < 0)
    return rv;

  rv = fs::is_same_file(path_,*fd_st_);
  if(rv < 0)
    return rv;

  return ((rv == 1) ? 0 : -ESTALE);
}

static
void
_remove_own_destination(const fs::path &path_,
                        const int       fd_)
{
  // Skip cleanup when the path no longer names the staged object.
  struct stat st;

  if(::_check_path_identity(path_,fd_,&st) < 0)
    return;

  fs::unlink(path_);
}

// fsync, treating a filesystem which cannot sync this object as
// success: nothing more durable is available there.
static
int
_sync(const int fd_)
{
  const int rv = fs::fsync(fd_);

  if((rv == -EINVAL) || (rv == -EROFS) ||
     (rv == -ENOTSUP) || (rv == -EOPNOTSUPP))
    return 0;

  return rv;
}

static
int
_sync_dir(const fs::path &path_)
{
  int rv;
  int fd;

  fd = fs::open_dir_ro(path_);
  if(fd < 0)
    return fd;

  rv = ::_sync(fd);
  fs::close(fd);

  return rv;
}

// Make the published name durable: the branch root and every directory
// down to the copy's, any of which clonepath may have just created.
// Each is opened relative to its parent, so no path is rebuilt or
// resolved again.
static
int
_sync_dirs(const fs::path &branch_,
           const fs::path &fusedir_)
{
  int rv;
  int fd;

  fd = fs::open_dir_ro(branch_);
  if(fd < 0)
    return fd;

  rv = ::_sync(fd);
  for(auto name = fusedir_.begin(); (rv == 0) && (name != fusedir_.end()); ++name)
    {
      const int child = fs::openat(fd,name->c_str(),O_RDONLY|O_DIRECTORY);

      fs::close(fd);
      if(child < 0)
        return child;
      fd = child;
      rv = ::_sync(fd);
    }
  fs::close(fd);

  return rv;
}

// A duplicate on any branch could be exposed when the source is unlinked.
// Check even branches that the create policy cannot select.
static
int
_destination_candidates(const fs::path      &src_branch_,
                        const fs::path      &fusepath_,
                        const Branches::Ptr &branches_,
                        Branches::Ptr       *candidates_)
{
  int rv;
  struct stat src_st;

  rv = fs::stat(src_branch_,&src_st);
  if(rv < 0)
    return rv;

  for(const Branch &branch : *branches_)
    {
      struct stat st;

      rv = fs::stat(branch.path.c_str(),&st);
      if(rv < 0)
        return rv;
      if(fs::same_inode(st,src_st))
        continue;

      rv = fs::lstat((branch.path / fusepath_).c_str(),&st);
      if(rv == 0)
        return -EEXIST;
      if(rv != -ENOENT)
        return rv;
      if(branch.ro_or_nc())
        continue;

      if(!*candidates_)
        {
          *candidates_ = std::make_shared<Branches::Impl>(&branches_->minfreespace());
          (*candidates_)->reserve(branches_->size());
        }
      (*candidates_)->push_back(branch);
    }

  return 0;
}

int
fs::movefile(const Policy::Create &createFunc_,
             const Branches::Ptr  &branches_,
             const fs::path       &branchpath_,
             const fs::path       &fusepath_,
             const int             origfd_,
             fs::MoveHooks        &hooks_)
{
  int rv;
  int srcfd;
  int origfd_flags;
  struct stat st;
  fs::path fusedir;
  fs::path src_branch;
  fs::path src_filepath;
  fs::path dst_filepath;
  fs::StagedCopy staged;
  Branches::Ptr candidates;
  std::vector<Branch*> dst_branch;

  // `branchpath_` is where the handle last saw the file; findonfs
  // confirms it, or finds the branch the file is on now.
  src_branch = branchpath_;
  rv = fs::findonfs(branches_,fusepath_,origfd_,&src_branch,&st);
  if(rv < 0)
    return rv;

  rv = ::_destination_candidates(src_branch,fusepath_,branches_,&candidates);
  if(rv < 0)
    return rv;
  if(!candidates)
    return -ENOSPC;

  // Ask by the parent directory, as create does. The file isn't on the
  // destination yet, and the existing path policies (ep*) only pick a
  // branch that already has the path they are given.
  fusedir = fusepath_.parent_path();

  rv = createFunc_(candidates,fusedir,dst_branch);
  if(rv < 0)
    return rv;
  if(dst_branch.empty())
    return -ENOSPC;

  origfd_flags = fs::getfl(origfd_);
  if(origfd_flags < 0)
    return origfd_flags;

  if(fs::has_space(dst_branch[0]->path,st.st_size) == false)
    return -ENOSPC;

  rv = hooks_.check();
  if(rv < 0)
    return rv;

  rv = fs::clonepath(src_branch,dst_branch[0]->path,fusedir);
  if(rv < 0)
    return -ENOSPC;

  src_filepath = src_branch / fusepath_;
  dst_filepath = dst_branch[0]->path / fusepath_;

  // The read/write copy fallback needs a readable, buffered descriptor.
  // Reopen the pinned inode so the application's I/O flags stay intact.
  srcfd = origfd_;
  if(((origfd_flags & O_ACCMODE) == O_WRONLY) || (origfd_flags & O_DIRECT))
    {
      srcfd = fs::open_fd(origfd_,O_RDONLY|O_NONBLOCK);
      if(srcfd < 0)
        return srcfd;
    }
  DEFER { if(srcfd != origfd_) fs::close(srcfd); };

  rv = fs::copyfile_stage(srcfd,dst_filepath,true,&staged);
  if(rv < 0)
    return rv;
  // staged.fd pins the copy whatever its name: every handle is prepared
  // from it, and every cleanup can tell it from a replacement. Until the
  // source is removed, any failure removes the copy again: by its
  // temporary name, then once published by its final name.
  DEFER { fs::close(staged.fd); };
  MAKE_DEFER(unstage) { fs::unlink(staged.path); };

  // The source is removed only once the copy and its name are durable,
  // so a crash can never leave the file's name without its data. This
  // also surfaces a destination that runs out of space only on flush.
  rv = ::_sync(staged.fd);
  if(rv < 0)
    return rv;

  rv = fs::copyfile_publish(staged,dst_filepath);
  if(rv < 0)
    return rv;
  unstage.dismiss();
  MAKE_DEFER(unpublish) { ::_remove_own_destination(dst_filepath,staged.fd); };

  rv = ::_sync_dirs(dst_branch[0]->path,fusedir);
  if(rv < 0)
    return rv;

  rv = hooks_.prepare(staged.fd,dst_branch[0]->path);
  if(rv < 0)
    return rv;

  // Preparation may have taken time. Abort if the names no longer
  // describe the copy and the source.
  rv = ::_check_path_identity(dst_filepath,staged.fd,&st);
  if(rv < 0)
    return rv;
  rv = ::_check_path_identity(src_filepath,srcfd,&st);
  if(rv < 0)
    return rv;

  // A change made by path - chmod, chown, utimes, truncate, a new link
  // or an xattr change - doesn't wait for the group lock. One that
  // reached the source after it was copied would be lost with the
  // source; a new link would keep its name on the original.
  if(fs::file_changed(staged.src_st,st))
    return -EBUSY;

  rv = fs::unlink(src_filepath);
  if(rv < 0)
    return rv;
  unpublish.dismiss();

  // Irreversibility starts here. commit performs no open, allocation, or
  // pathname cleanup, and runs first so the handles switch without
  // waiting for the sync below. Make the removal durable as well, so a
  // crash cannot bring back the original to shadow the copy. The move
  // has completed, so a failure is logged rather than undone.
  hooks_.commit();

  rv = ::_sync_dir(src_filepath.parent_path());
  if(rv < 0)
    SysLog::error("moveonenospc: moved {} from {} but could not sync"
                  " the removal: {}",
                  fusepath_.string(),src_branch.string(),strerror(-rv));

  return 0;
}
