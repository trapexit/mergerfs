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

#include "moveonenospc.hpp"

#include "config.hpp"
#include "errno.hpp"
#include "fs_close.hpp"
#include "fs_dup2.hpp"
#include "fs_fstat.hpp"
#include "fs_getfl.hpp"
#include "fs_is_same_file.hpp"
#include "fs_movefile.hpp"
#include "fs_open_fd.hpp"
#include "rename_exdev_staging.hpp"
#include "state.hpp"
#include "syslog.hpp"

#include <new>
#include <vector>

#include <sys/resource.h>
#include <sys/stat.h>


// A move cannot switch the handles of another node of the same file
// (see fileinfo.hpp): they would stay on the original and their writes
// would be lost. Refuse while any other node has the file st_
// describes open.
//
// An entry's canonical descriptor keeps its number while the entry
// exists, so reading it needs no lock, and the entry can be neither
// erased nor its canonical freed while it is being visited. This costs
// an fstat per open file, paid only by a relocation, which already
// copies the whole file.
static
int
_open_through_other_node(const FileInfo::Shared *shared_,
                         const struct stat      &st_)
{
  const bool no_other_node = state.open_files.cvisit_while([&](const auto &v_)
    {
      struct stat other;
      const FileInfo *fi = v_.second.fi;

      if(fi->shared.get() == shared_)
        return true;
      if(fs::fstat(fi->fd,&other) < 0)
        return true;

      return !fs::same_inode(other,st_);
    });

  return (no_other_node ? 0 : -EBUSY);
}

// One transaction for every handle of the trigger's node. Preparation
// retains handles_mutex through commit: release() can erase the
// node-map entry, but cannot unregister and free a handle whose pointer
// is in entries. Locking is described in fileinfo.hpp.
//
// refusal() holds every reason to refuse the move. check() runs it
// before the copy, so a lasting reason doesn't cost a copy on every
// ENOSPC write, and prepare() again once every handle is prepared, as
// late as possible before the unlink.
struct RebindTransaction final : public fs::MoveHooks
{
  struct Entry
  {
    FileInfo *fi;
    int fd;
    fs::path branchpath;
    // The trigger's fusepath, for a handle recorded under another name.
    fs::path fusepath;
  };

  explicit
  RebindTransaction(const FileInfo *trigger_)
    : trigger(trigger_),
      shared(*trigger_->shared)
  {
  }

  ~RebindTransaction()
  {
    // Before commit these are provisional destination fds. Afterwards
    // they have been duplicated onto the handles' own descriptor
    // numbers. Closing them never touches the handles.
    for(Entry &entry : entries)
      if(entry.fd >= 0)
        fs::close(entry.fd);
  }

  // Every reason to refuse the move. Caller holds handles_mutex.
  int
  refusal() const
  {
    int rv;
    struct stat st;
    struct rlimit rl;

    // An entry staged by the rename-exdev fallback is reachable through a
    // published replacement symlink pointing into it, and staged trees
    // carry their own rollback bookkeeping: moving one would strand the
    // published name.
    if(rename_exdev::is_staged(trigger->fusepath))
      return -EPERM;

    rv = fs::fstat(trigger->fd,&st);
    if(rv < 0)
      return rv;

    // A move copies the file and removes the source name. With more than
    // one link the other names would stay on the original inode and the
    // names would describe different files afterwards. A link made after
    // this check changes ctime, which movefile checks just before the
    // unlink.
    if(st.st_nlink != 1)
      return -EPERM;

    // dup2 fails with EBADF when the target number is at or above the
    // soft descriptor limit, which can have been lowered since a handle
    // was opened.
    rv = ::getrlimit(RLIMIT_NOFILE,&rl);
    if(rv < 0)
      return -errno;
    for(const FileInfo *fi : shared.handles)
      if((rlim_t)fi->fd >= rl.rlim_cur)
        return -EMFILE;

    return ::_open_through_other_node(&shared,st);
  }

  int
  check() final
  {
    std::lock_guard<std::mutex> lk(shared.handles_mutex);

    return refusal();
  }

  // Preparation allocates after publication. Allocation failure takes
  // the mover's ordinary rollback path rather than letting an exception
  // strand a destination which blocks every later attempt.
  int
  prepare(const int       dstfd_,
          const fs::path &branchpath_) noexcept final
  {
    try
      {
        return _prepare(dstfd_,branchpath_);
      }
    catch(const std::bad_alloc&)
      {
        return -ENOMEM;
      }
  }

  void
  commit() noexcept final
  {
    // Only dup2 and allocation-free swaps remain after the irreversible
    // unlink. dup2 onto a descriptor that is open and below the limit
    // checked in prepare cannot fail on Linux or FreeBSD; should one
    // fail anyway that handle stays on the original and is counted so
    // relocate can report it.
    for(Entry &entry : entries)
      {
        if(fs::dup2(entry.fd,entry.fi->fd) < 0)
          {
            unswitched++;
            trigger_unswitched |= (entry.fi == trigger);
            continue;
          }
        entry.fi->branch.path.swap(entry.branchpath);
        if(!entry.fusepath.empty())
          entry.fi->fusepath.swap(entry.fusepath);
      }

    attr_lock.unlock();
    handles_lock.unlock();
  }

  // The handle whose write triggered the move; its pending request keeps
  // it alive.
  const FileInfo *trigger;
  FileInfo::Shared &shared;
  std::vector<Entry> entries;
  std::unique_lock<std::mutex> handles_lock;
  std::unique_lock<RWLock> attr_lock;
  unsigned unswitched     = 0;
  bool trigger_unswitched = false;

private:
  int
  _prepare(const int       dstfd_,
           const fs::path &branchpath_)
  {
    int flags;
    int fd;
    int rv;

    handles_lock = std::unique_lock<std::mutex>(shared.handles_mutex);

    entries.reserve(shared.handles.size());
    for(FileInfo *fi : shared.handles)
      {
        // Allocate and copy everything commit needs before the source
        // unlink. An entry with fd == -1 owns nothing on an error exit.
        entries.push_back({fi,-1,branchpath_,{}});

        // The trigger's fusepath is the file's surviving name: the
        // relocation keeps it on the destination branch and removes the
        // source. A handle opened under a name since renamed away gets
        // its own copy of it here, as commit must not allocate.
        if(fi->fusepath != trigger->fusepath)
          entries.back().fusepath = trigger->fusepath;

        flags = fs::getfl(fi->fd);
        if(flags < 0)
          return flags;
        fd = fs::open_fd(dstfd_,flags);
        if(fd < 0)
          return fd;
        entries.back().fd = fd;
      }

    // A node that opened the file during the copy, or a link made since,
    // also refuses the move; the mover's failure path then removes the
    // published copy.
    rv = refusal();
    if(rv < 0)
      return rv;

    // From the source unlink until commit the handles still describe
    // the original, which then reports st_nlink 0. Hold attribute
    // readers off for that window only.
    attr_lock = std::unique_lock<RWLock>(shared.attr_lock);

    return 0;
  }
};

std::unique_lock<RWLock>
moveonenospc::lock_for_move(const FileInfo *fi_)
{
  if(!fi_->shared || !cfg.moveonenospc.policy())
    return {};

  return std::unique_lock<RWLock>(fi_->shared->lock);
}

int
moveonenospc::relocate(FileInfo *fi_)
{
  int rv;

  // The enable state and policy are one snapshot: setxattr can change
  // the option while this relocation runs.
  const Policy::Create policy = cfg.moveonenospc.policy();
  if(!policy)
    return -ENOSPC;

  RebindTransaction transaction(fi_);

  rv = fs::movefile(policy,
                    cfg.branches,
                    fi_->branch.path,
                    fi_->fusepath,
                    fi_->fd,
                    transaction);
  if(transaction.unswitched != 0)
    SysLog::crit("moveonenospc: {} handle(s) of '{}' could not be switched"
                 " to the relocated copy and still write to the unlinked original",
                 transaction.unswitched,
                 fi_->fusepath.string());
  // The retried write must not land in the unlinked original.
  if(transaction.trigger_unswitched)
    return -EIO;

  return rv;
}
