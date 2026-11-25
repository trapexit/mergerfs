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

#include "branches.hpp"
#include "fs_path.hpp"
#include "policy.hpp"

#include <string>


namespace fs
{
  // The caller's part of a move: whether it may happen, and the
  // descriptors that follow the file. Every reason to refuse the move
  // belongs to check() and prepare(); movefile itself only gives up
  // when its copy no longer matches the source.
  class MoveHooks
  {
  public:
    // Runs once a destination with room is chosen, before anything is
    // created there: a full pool refuses without it, and a lasting
    // reason to refuse costs no copy. A negative errno refuses.
    virtual
    int
    check() = 0;

    // Runs after publication, as late as possible before the source is
    // removed. dstfd pins the copy; use fs::open_fd(dstfd,flags) for
    // data descriptors. A negative errno refuses. It must not throw:
    // the published copy has to be removed again.
    virtual
    int
    prepare(const int       dstfd,
            const fs::path &branchpath) noexcept = 0;

    // Runs after a successful source unlink and cannot fail.
    virtual
    void
    commit() noexcept = 0;

  protected:
    ~MoveHooks() = default;
  };

  // Copy the file origfd describes to a branch chosen by policy, then
  // remove the source. The copy is durable, under its final name,
  // before the source is removed. Returns 0 only after hooks.commit();
  // any earlier failure removes the copy and changes nothing else.
  int
  movefile(const Policy::Create &policy,
           const Branches::Ptr  &branches,
           const fs::path       &branchpath,
           const fs::path       &fusepath,
           const int             origfd,
           MoveHooks            &hooks);
}
