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

#include "fileinfo.hpp"
#include "rwlock.hpp"

#include <mutex>


// Relocation of a file whose write ran out of space. The handle group
// and its locks are described in fileinfo.hpp.
namespace moveonenospc
{
  // fi's group lock taken exclusively, if a move could relieve its
  // ENOSPC: its node has a group and moveonenospc is still enabled.
  // Otherwise an empty lock, so a write that can't be relocated doesn't
  // hold off every handle's writes.
  std::unique_lock<RWLock>
  lock_for_move(const FileInfo *fi);

  // Copy the file fi writes to onto a branch with room, remove the
  // source and switch every handle of fi's group to the copy. Call with
  // the lock above held. Returns 0 once fi writes to the copy, else a
  // negative errno.
  int
  relocate(FileInfo *fi);
}
