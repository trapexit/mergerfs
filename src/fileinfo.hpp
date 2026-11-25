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

/*
  FILEINFO - OPEN FILE METADATA
  =============================

  This file defines the FileInfo class which stores metadata for an open
  file. Each create and opened file get its own instance while the
  first one of any set of concurrently open files will be stored in
  open_files map for reference but always pass around through
  fuse_file_info_t.fh.

  FUSE FILE HANDLE CONVERSION
  ---------------------------

  FUSE uses a 64-bit file handle (fuse_file_info_t.fh). We convert between
  FileInfo* and fh using simple pointer casting:

  - to_fh(FileInfo*): Casts pointer to uint64_t for FUSE
  - from_fh(uint64_t): Casts back to FileInfo pointer

  This is safe because FileInfo objects remain valid until the last close.

  See fuse_open.cpp and fuse_release.cpp for how FileInfo is used in the
  open/close flow.

  SHARED STATE AND MOVEONENOSPC
  -----------------------------

  Every handle of a kernel node that can be relocated - the canonical
  FileInfo and every later handle opened from it - shares one Shared
  object, its group. Its handle list lets moveonenospc prepare and then
  atomically switch every descriptor to the relocated copy.

  Only a node that can be relocated has a group. That is decided once,
  at the node's first open, before its open_files entry is inserted:
  moveonenospc must be enabled and the node must have no kernel
  passthrough ID, which stays on the original file and cannot be
  switched. Every other node has no group and its handles take no lock,
  so they cost nothing; enabling moveonenospc at runtime applies to
  nodes first opened afterwards.

  A move switches each handle with dup2 onto its existing descriptor
  number, so FileInfo::fd never changes while the handle is open and
  reads need no lock: they complete on the original, whose bytes the
  copy matches, or on the copy. Shared::lock is held shared by every
  operation that changes the file, and by opens, and exclusively by a
  move for its whole duration (lock_for_change()). Shared::attr_lock is
  held shared by fgetattr and statx, which also read the handle's branch
  and fusepath (lock_for_attr()), and exclusively by a move only from
  before the source unlink until every handle is switched. Both are
  writer preferring (see rwlock.hpp): a waiting move holds off new
  shared holders, so neither may be taken shared twice by one thread.
  Shared::handles_mutex protects the handle list and is acquired after
  lock when both are needed. Handles unregister before their descriptors
  are closed, so a mover cannot retain an object whose fd number was
  reused.

  The kernel can reach one file through more than one node: a hardlink
  whose other name was removed while both were open, a rename made
  directly on a branch while the file was open, or overlapping branches.
  Those handles are in other groups, which a move cannot switch, so a
  move is refused while any other node has the file open (see
  moveonenospc.cpp).

  Lock order, where several are held: a group is locked Shared::lock
  (shared or exclusive), then Shared::handles_mutex, then the
  open_files map's internal locks, then Shared::attr_lock. Nothing
  acquires them in another order.
*/

#pragma once

#include "assert.hpp"
#include "branch.hpp"
#include "fh.hpp"
#include "fs_close.hpp"
#include "fs_open_fd.hpp"
#include "fs_path.hpp"
#include "rwlock.hpp"

#include "base_types.h"

#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>


class FileInfo : public FH
{
public:
  struct Shared
  {
    // RWLock is cache-line aligned, so each lock has its own lines and
    // fgetattr's updates of attr_lock don't invalidate the line every
    // write reads.
    RWLock lock;
    RWLock attr_lock;
    std::mutex handles_mutex;
    std::vector<FileInfo*> handles;
  };

public:
  static FileInfo *from_fh(const u64 fh_);
  static u64       to_fh(const FileInfo*);

public:
  // The first handle of a node. It has no group until make_movable().
  FileInfo(const int       fd_,
           const Branch   &branch_,
           const fs::path &fusepath_,
           const bool      direct_io_)
    : FH(fusepath_),
      fd(fd_),
      branch(branch_),
      direct_io(direct_io_)
  {
  }

  // A later handle of canonical_'s node, opened from its descriptor
  // with flags_. The group lock is held shared while the descriptor is
  // opened and registered, so a move either includes the handle or
  // finished before it was opened.
  static
  int
  reopen(const FileInfo &canonical_,
         const fs::path &fusepath_,
         const int       flags_,
         const bool      direct_io_,
         FileInfo      **fi_)
  {
    int fd;
    auto lk = canonical_.lock_for_change();

    fd = fs::open_fd(canonical_.fd,flags_);
    if(fd < 0)
      return fd;

    *fi_ = new FileInfo(fd,canonical_,fusepath_,direct_io_);

    return 0;
  }

  // Unregisters the handle, then closes its descriptor. A mover holds
  // handles_mutex from preparation through commit, so it never uses a
  // handle whose descriptor was closed and its number reused.
  ~FileInfo()
  {
    if(shared)
      {
        std::lock_guard<std::mutex> lk(shared->handles_mutex);
        std::erase(shared->handles,this);
      }

    fs::close(fd);
  }

  // Held by every operation that changes the file, so a move never
  // copies a file still being changed. Nothing for a node without a
  // group.
  [[nodiscard]]
  std::shared_lock<RWLock>
  lock_for_change() const
  {
    if(shared)
      return std::shared_lock<RWLock>(shared->lock);
    return {};
  }

  // Held by fgetattr and statx, which read branch and fusepath and must
  // not see the unlinked original during a move's switch. Nothing for a
  // node without a group.
  [[nodiscard]]
  std::shared_lock<RWLock>
  lock_for_attr() const
  {
    if(shared)
      return std::shared_lock<RWLock>(shared->attr_lock);
    return {};
  }

  FileInfo(const FileInfo&) = delete;
  FileInfo& operator=(const FileInfo&) = delete;

private:
  friend class State;

  // Gives the first handle of a node that can be relocated its group.
  // Called only by State::insert_open_file, just before the node's
  // open_files entry is inserted; see above.
  void
  make_movable()
  {
    shared = std::make_shared<Shared>();
    shared->handles.push_back(this);
  }

  FileInfo(const int       fd_,
           const FileInfo &canonical_,
           const fs::path &fusepath_,
           const bool      direct_io_)
    : FH(fusepath_),
      fd(fd_),
      branch(canonical_.branch),
      direct_io(direct_io_),
      shared(canonical_.shared)
  {
    if(!shared)
      return;

    std::lock_guard<std::mutex> lk(shared->handles_mutex);
    shared->handles.push_back(this);
  }

public:
  u64 to_fh() const;

public:
  int fd;
  Branch branch;
  u32 direct_io:1;
  // Null for a node that is never relocated. Set only before the node's
  // open_files entry is inserted, so readers need no lock.
  std::shared_ptr<Shared> shared;
};

inline
u64
FileInfo::to_fh(const FileInfo *fi_)
{
  return reinterpret_cast<u64>(fi_);
}

inline
u64
FileInfo::to_fh() const
{
  return to_fh(this);
}

inline
FileInfo*
FileInfo::from_fh(const u64 fh_)
{
  return reinterpret_cast<FileInfo*>(fh_);
}
