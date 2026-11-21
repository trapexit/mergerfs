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

#include "tofrom_string.hpp"

#include <atomic>
#include <string>


template<typename E>
class Enum : public ToFromString
{
public:
  typedef E ENUM;

public:
  Enum()
  {
  }

  Enum(const ENUM data_)
    : _data(data_)
  {
  }

  // The option values are set at runtime through xattrs while request
  // threads read them, so the storage is atomic. Copies take a
  // snapshot since several call sites pass options by value.
  Enum(const Enum &o_)
    : _data(o_._data.load())
  {
  }

  Enum<ENUM>&
  operator=(const Enum &o_)
  {
    _data = o_._data.load();
    return *this;
  }

public:
  Enum<ENUM>&
  operator=(const ENUM data_)
  {
    _data = data_;
    return *this;
  }

  Enum<ENUM>&
  operator=(const std::string &s_)
  {
    from_string(s_);
    return *this;
  }

public:
  operator ENUM() const
  {
    return _data.load();
  }

public:
  bool operator==(const ENUM data_) const
  {
    return (_data.load() == data_);
  }

public:
  std::string to_string() const final;
  int from_string(const std::string_view) final;

public:
  int to_int() const
  {
    return (int)_data.load();
  }

private:
  std::atomic<ENUM> _data;
};
