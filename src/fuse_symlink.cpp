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

#include "fuse_symlink.hpp"

#include "branches.hpp"
#include "config.hpp"
#include "errno.hpp"
#include "error.hpp"
#include "fs_clonepath.hpp"
#include "fs_close.hpp"
#include "fs_fstat.hpp"
#include "fs_is_rofs.hpp"
#include "fs_is_same_file.hpp"
#include "fs_lstat.hpp"
#include "fs_mkdirat.hpp"
#include "fs_open.hpp"
#include "fs_openat.hpp"
#include "fs_path.hpp"
#include "fs_inode.hpp"
#include "fs_renameat.hpp"
#include "fs_symlink.hpp"
#include "fs_symlink_as.hpp"
#include "fs_unlink.hpp"
#include "fuse_getattr.hpp"
#include "rnd.hpp"
#include "syslog.hpp"
#include "to_neg_errno.hpp"
#include "ugid.hpp"

#include "fuse.h"
#include "scope_guard/scope_guard.hpp"

#include <algorithm>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

enum class SymlinkMode
{
  CREATE_AS,
  PRESERVE_OWNER
};


#if defined(__linux__) || \
    (defined(__FreeBSD__) && defined(AT_EMPTY_PATH) && defined(O_PATH))
static constexpr char SYMLINK_EXDEV_DIR[] = ".mergerfs_symlink_exdev";

// This single hidden root is private to the daemon. Opening it by
// descriptor and rejecting group/other access prevents another user
// from replacing a staged name while it is being fixed up or published.
static
int
_symlink_open_staging_root(const fs::path &branch_)
{
  int rv;
  struct stat st;
  const int dirflags = (O_RDONLY|O_DIRECTORY|O_CLOEXEC);

  const int branchfd = fs::open(branch_.c_str(),dirflags);
  if(branchfd < 0)
    return branchfd;
  DEFER { fs::close(branchfd); };

  rv = fs::mkdirat(branchfd,SYMLINK_EXDEV_DIR,0700);
  if((rv < 0) && (rv != -EEXIST))
    return rv;

  const int stagefd = fs::openat(branchfd,
                                 SYMLINK_EXDEV_DIR,
                                 dirflags|O_NOFOLLOW);
  if(stagefd < 0)
    return stagefd;

  rv = fs::fstat(stagefd,&st);
  if(rv < 0)
    {
      fs::close(stagefd);
      return rv;
    }
  if(!S_ISDIR(st.st_mode) ||
     (st.st_uid != ::geteuid()) ||
     (st.st_mode & 077))
    {
      fs::close(stagefd);
      return -EPERM;
    }

  // Clear an inherited setgid bit on our pinned directory so creation
  // with source credentials yields the source UID and GID without
  // depending on CAP_CHOWN. Publication preserves those IDs.
  if(st.st_mode & S_ISGID)
    {
      rv = ::to_neg_errno(::fchmod(stagefd,
                                   st.st_mode & 07777 & ~S_ISGID));
      if(rv < 0)
        {
          fs::close(stagefd);
          return rv;
        }
    }

  return stagefd;
}

// Create the symlink through the private staging directory and publish
// it at `linkpath_`. When the creation is finally verified the
// identity of the new link is taken from the pinned descriptor
// (`dev_`/`ino_`), before the staged link is released to its public
// name; the caller must not rediscover it by querying the public path.
static
int
_symlink_staged(const ugid_t    ugid_,
                const char     *target_,
                const fs::path &branch_,
                const fs::path &linkpath_,
                dev_t          *dev_,
                ino_t          *ino_)
{
  int rv;
  struct stat st;
  std::string stagedname;
  const int dirflags = (O_RDONLY|O_DIRECTORY|O_CLOEXEC);

  const int parentfd = fs::open(linkpath_.parent_path().c_str(),dirflags);
  if(parentfd < 0)
    return parentfd;
  DEFER { fs::close(parentfd); };

  const int stagefd = ::_symlink_open_staging_root(branch_);
  if(stagefd < 0)
    return -EXDEV;
  DEFER { fs::close(stagefd); };

  rv = -EEXIST;
  for(int attempt = 0; attempt < 16; ++attempt)
    {
      stagedname = std::to_string(RND::rand64());
#if defined __linux__
      {
        const ugid::SetGuard _(ugid_);

        rv = ::to_neg_errno(::symlinkat(target_,
                                        stagefd,
                                        stagedname.c_str()));
      }
      if((rv == -EACCES) || (rv == -EPERM))
        rv = ::to_neg_errno(::symlinkat(target_,
                                        stagefd,
                                        stagedname.c_str()));
#else
      rv = ::to_neg_errno(::symlinkat(target_,
                                      stagefd,
                                      stagedname.c_str()));
#endif
      if(rv != -EEXIST)
        break;
    }
  if(rv < 0)
    return rv;

  // Only clean up a name in the pinned private staging directory. Never
  // unlink the public destination on an ownership or publication error.
  bool staged = true;
  DEFER { if(staged) ::unlinkat(stagefd,stagedname.c_str(),0); };

  const int pin = fs::openat(stagefd,
                             stagedname,
                             O_PATH|O_NOFOLLOW|O_CLOEXEC);
  if(pin < 0)
    return pin;
  DEFER { fs::close(pin); };

  rv = fs::fstat(pin,&st);
  if(rv < 0)
    return rv;
  if(!S_ISLNK(st.st_mode))
    return -EPERM;
  if((st.st_uid != ugid_.uid) || (st.st_gid != ugid_.gid))
    {
      if(::fchownat(pin,"",ugid_.uid,ugid_.gid,AT_EMPTY_PATH) < 0)
        return -EXDEV;
      rv = fs::fstat(pin,&st);
      if(rv < 0)
        return rv;
      if((st.st_uid != ugid_.uid) || (st.st_gid != ugid_.gid))
        return -EXDEV;
    }

  // The staged link's identity is final now: publication either moves
  // this inode or links it, never replaces it.
  if(dev_ != NULL)
    *dev_ = st.st_dev;
  if(ino_ != NULL)
    *ino_ = st.st_ino;

  const std::string filename = linkpath_.filename().string();
#if defined __linux__
  rv = fs::renameat_noreplace(stagefd,stagedname,parentfd,filename);
  if(rv == 0)
    {
      staged = false;
      return 0;
    }
  if(rv != -EOPNOTSUPP)
    return rv;
#endif

  // The staged name cannot be replaced by another user. linkat with
  // flags=0 links the symlink inode and cannot overwrite the destination.
  return ::to_neg_errno(::linkat(stagefd,stagedname.c_str(),parentfd,filename.c_str(),0));
}
#endif

static
int
_symlink_preserve_owner(const ugid_t    ugid_,
                        const char     *target_,
                        const fs::path &branch_,
                        const fs::path &linkpath_,
                        dev_t          *dev_,
                        ino_t          *ino_)
{
#if defined(__linux__) || \
    (defined(__FreeBSD__) && defined(AT_EMPTY_PATH) && defined(O_PATH))
  return ::_symlink_staged(ugid_,target_,branch_,linkpath_,dev_,ino_);
#else
  (void)dev_;
  (void)ino_;
  return -EXDEV;
#endif
}

static
bool
_protected_symlinks()
{
  int fd;
  char c = '1';

  fd = ::open("/proc/sys/fs/protected_symlinks",O_RDONLY|O_CLOEXEC);
  if(fd < 0)
    return true;
  if(::read(fd,&c,1) != 1)
    c = '1';
  ::close(fd);

  return (c != '0');
}

// With fs.protected_symlinks (on by default) a symlink in a sticky,
// world-writable directory can only be followed by its owner, root
// included, unless the directory's owner also owns it. A replacement
// symlink owned by the source's owner there would be unusable by
// everyone else, so refuse to create one. The EXDEV fallbacks then
// return EXDEV, as when they are disabled (`mv` copies instead).
static
int
_symlink_check_followable(const fs::path &dirpath_,
                          const fs::path &clonedirpath_,
                          const ugid_t    ugid_)
{
#if defined __linux__
  int rv;
  struct stat st;

  rv = fs::lstat(dirpath_,&st);
  if(rv == -ENOENT)
    rv = fs::lstat(clonedirpath_,&st);
  if(rv < 0)
    return 0;
  if((st.st_mode & (S_ISVTX|S_IWOTH)) != (S_ISVTX|S_IWOTH))
    return 0;
  if(st.st_uid == ugid_.uid)
    return 0;
  if(!::_protected_symlinks())
    return 0;

  return -EXDEV;
#else
  (void)dirpath_;
  (void)clonedirpath_;
  (void)ugid_;

  return 0;
#endif
}

// `dev_`/`ino_` are only set by the PRESERVE_OWNER mode, where the
// new link is created through a pinned descriptor; the aggregate
// paths pass NULL and never report an identity.
static
int
_symlink_loop_core(const ugid_t      ugid_,
                   const SymlinkMode mode_,
                   const fs::path   &newbranch_,
                   const char       *target_,
                   const fs::path   &linkpath_,
                   struct stat      *st_,
                   dev_t            *dev_,
                   ino_t            *ino_)
{
  int rv;
  fs::path fullnewpath;

  fullnewpath = newbranch_ / linkpath_;

  if(mode_ == SymlinkMode::PRESERVE_OWNER)
    rv = ::_symlink_preserve_owner(ugid_,target_,newbranch_,fullnewpath,dev_,ino_);
  else
    rv = fs::symlink_as(ugid_,target_,fullnewpath);

  if((rv >= 0) && (st_ != NULL) && (st_->st_ino == 0))
    {
      fs::lstat(fullnewpath,st_);
      if(st_->st_ino != 0)
        fs::inode::calc(newbranch_,
                        linkpath_,
                        st_);
    }

  return rv;
}

static
int
_symlink_loop(const ugid_t                ugid_,
              const SymlinkMode          mode_,
              const fs::path             &existingbranch_,
              const std::vector<Branch*> &newbranches_,
              const char                 *target_,
              const fs::path             &linkpath_,
              const fs::path             &newdirpath_,
              struct stat                *st_,
              dev_t                      *dev_,
              ino_t                      *ino_)
{
  int rv;
  Err err;

  for(auto &newbranch :newbranches_)
    {
      rv = fs::clonepath(existingbranch_,
                         newbranch->path,
                         newdirpath_);
      if(rv < 0)
        err = rv;
      else
        err = ::_symlink_loop_core(ugid_,
                                   mode_,
                                   newbranch->path,
                                   target_,
                                   linkpath_,
                                   st_,
                                   dev_,
                                   ino_);
    }

  return err;
}

static
int
_symlink(const ugid_t          ugid_,
         const SymlinkMode     mode_,
         const Policy::Search &searchFunc_,
         const Policy::Create &createFunc_,
         const Branches::Ptr   branches_,
         const char           *target_,
         const fs::path       &linkpath_,
         struct stat          *st_)
{
  int rv;
  fs::path newdirpath;
  std::vector<Branch*> newbranches;
  std::vector<Branch*> existingbranches;

  newdirpath = linkpath_.parent_path();

  rv = searchFunc_(branches_,newdirpath,existingbranches);
  if(rv < 0)
    return rv;
  if(existingbranches.empty())
    return -ENOENT;

  rv = createFunc_(branches_,newdirpath,newbranches);
  if(rv < 0)
    return rv;
  if(newbranches.empty())
    return -ENOENT;

  // Check every destination before cloning or creating anything. A
  // missing destination inherits the source directory's owner and mode.
  if(mode_ == SymlinkMode::PRESERVE_OWNER)
    {
      const fs::path clonedirpath = existingbranches[0]->path / newdirpath;

      for(auto &newbranch : newbranches)
        {
          rv = ::_symlink_check_followable(newbranch->path / newdirpath,
                                           clonedirpath,
                                           ugid_);
          if(rv < 0)
            return rv;
        }
    }

  return ::_symlink_loop(ugid_,
                         mode_,
                         existingbranches[0]->path,
                         newbranches,
                         target_,
                         linkpath_,
                         newdirpath,
                         st_,
                         NULL,
                         NULL);
}

// The rename fallback's strict preparation: like `_symlink` with
// PRESERVE_OWNER, but bound to the caller's branch set and with the
// opposite failure contract. Every selected branch must end up with
// the link; the first branch which fails ends the loop and the caller
// learns of it together with the links which were already created.
// `prepared_` is expected to be empty.
static
int
_symlink_prepare(const Branches::Ptr          &branches_,
                 const ugid_t                  owner_,
                 const char                   *target_,
                 const fs::path               &linkpath_,
                 std::vector<FUSE::PreparedSymlink> &prepared_)
{
  int rv;
  fs::path newdirpath;
  std::vector<Branch*> newbranches;
  std::vector<Branch*> existingbranches;

  newdirpath = linkpath_.parent_path();

  rv = cfg.func.getattr.policy(branches_,newdirpath,existingbranches);
  if(rv < 0)
    return rv;
  if(existingbranches.empty())
    return -ENOENT;

  rv = cfg.func.symlink.policy(branches_,newdirpath,newbranches);
  if(rv < 0)
    return rv;
  if(newbranches.empty())
    return -ENOENT;

  // Check every destination before cloning or creating anything. A
  // missing destination inherits the source directory's owner and mode.
  {
    const fs::path clonedirpath = existingbranches[0]->path / newdirpath;

    for(auto &newbranch : newbranches)
      {
        rv = ::_symlink_check_followable(newbranch->path / newdirpath,
                                         clonedirpath,
                                         owner_);
        if(rv < 0)
          return rv;
      }
  }

  for(auto &newbranch : newbranches)
    {
      dev_t dev;
      ino_t ino;
      const fs::path fullnewpath = newbranch->path / linkpath_;

      rv = fs::clonepath(existingbranches[0]->path,
                         newbranch->path,
                         newdirpath);
      if(rv < 0)
        return rv;

      rv = ::_symlink_staged(owner_,target_,newbranch->path,fullnewpath,&dev,&ino);
      if(rv < 0)
        return rv;

      FUSE::PreparedSymlink record;
      record.branch = newbranch->path;
      record.path   = fullnewpath;
      record.dev    = dev;
      record.ino    = ino;
      prepared_.emplace_back(std::move(record));
    }

  return 0;
}

// A copy of the caller's branch set with every branch on a read-only
// filesystem marked, so the create policy skips them on the retry
// after EROFS. The caller's snapshot is never modified, and the copy
// shares the branch paths of the request the caller is serving.
static
Branches::Ptr
_branches_mark_ro_filesystems(const Branches::Ptr &branches_)
{
  Branches::Ptr copy;

  copy = std::make_shared<Branches::Impl>(&cfg.branches.minfreespace);
  *copy = *branches_;

  for(auto &branch : *copy)
    {
      if((branch.mode != Branch::Mode::RW) ||
         !fs::is_rofs_but_not_mounted_ro(branch.path))
        continue;

      branch.mode = Branch::Mode::RO;
    }

  return copy;
}

int
FUSE::symlink_prepare(const Branches::Ptr          &branches_,
                      const ugid_t                  owner_,
                      const char                   *target_,
                      const fs::path               &linkpath_,
                      std::vector<PreparedSymlink> &prepared_)
{
  int rv;

  prepared_.clear();

  rv = ::_symlink_prepare(branches_,owner_,target_,linkpath_,prepared_);
  if(rv != -EROFS)
    return rv;

  // The links of the failed attempt must not outlive it, and the same
  // name cannot be reused for the retry.
  symlink_unprepare(prepared_);

  // As with the ordinary symlink call, filesystems which turned
  // read-only are recorded globally. The retry still uses the
  // request's branch set: a local copy with those branches marked,
  // never a fresh snapshot of the current configuration.
  cfg.branches.find_and_set_mode_ro();

  return ::_symlink_prepare(::_branches_mark_ro_filesystems(branches_),
                            owner_,target_,linkpath_,prepared_);
}

void
FUSE::symlink_unprepare(std::vector<PreparedSymlink> &prepared_)
{
  for(const auto &record : prepared_)
    {
      int rv;

      rv = fs::is_same_file(record.path,record.dev,record.ino);
      if(rv == -ENOENT)
        continue;
      if(rv < 0)
        {
          SysLog::warning("rename-exdev: could not inspect prepared link {} (errno={})",
                          record.path.string(),
                          -rv);
          continue;
        }
      if(rv == 0)
        {
          SysLog::warning("rename-exdev: {} no longer refers to the prepared link; leaving it alone",
                          record.path.string());
          continue;
        }

      rv = fs::unlink(record.path);
      if(rv < 0)
        SysLog::error("rename-exdev: could not remove prepared link {} (errno={})",
                      record.path.string(),
                      -rv);
    }

  prepared_.clear();
}

static
int
_symlink_with_config(const ugid_t      ugid_,
                     const SymlinkMode mode_,
                     const char       *target_,
                     const fs::path   &linkpath_,
                     struct stat      *st_,
                     fuse_timeouts_t  *timeouts_)
{
  int rv;

  rv = ::_symlink(ugid_,
                  mode_,
                  cfg.func.getattr.policy,
                  cfg.func.symlink.policy,
                  cfg.branches,
                  target_,
                  linkpath_,
                  st_);
  if(rv == -EROFS)
    {
      cfg.branches.find_and_set_mode_ro();
      rv = ::_symlink(ugid_,
                      mode_,
                      cfg.func.getattr.policy,
                      cfg.func.symlink.policy,
                      cfg.branches,
                      target_,
                      linkpath_,
                      st_);
    }

  if(timeouts_ != NULL)
    {
      switch(cfg.follow_symlinks)
        {
        case FollowSymlinks::ENUM::NEVER:
          timeouts_->entry = ((rv >= 0) ?
                              cfg.cache_entry :
                              cfg.cache_negative_entry);
          timeouts_->attr  = cfg.cache_attr;
          break;
        default:
          timeouts_->entry = 0;
          timeouts_->attr  = 0;
          break;
        }
    }

  return rv;
}

int
FUSE::symlink_owned(const ugid_t      owner_,
                    const char       *target_,
                    const fs::path   &linkpath_,
                    struct stat      *st_,
                    fuse_timeouts_t  *timeouts_)
{
  return ::_symlink_with_config(owner_,
                                SymlinkMode::PRESERVE_OWNER,
                                target_,
                                linkpath_,
                                st_,
                                timeouts_);
}

int
FUSE::symlink(const fuse_req_ctx_t *ctx_,
              const char           *target_,
              const char           *linkpath_,
              struct stat          *st_,
              fuse_timeouts_t      *timeouts_)
{
  const fs::path linkpath{linkpath_};

  return ::_symlink_with_config(ctx_,
                                SymlinkMode::CREATE_AS,
                                target_,
                                linkpath,
                                st_,
                                timeouts_);
}
