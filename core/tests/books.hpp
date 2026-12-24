#pragma once
// The two books (T20): Book A (lob::MapBook) and Book B (lob::ArrayBook). The scenario tests are
// templates over the book type and run every scenario on both, through the same lob::match,
// lob::cancel_order, lob::amend_order and lob::submit templates.
#include <type_traits>
#include "lob/array_book.hpp"
#include "lob/book.hpp"
namespace lob::test {
// Book B's band when the test has no instrument: wide enough for every price the scenarios rest.
inline constexpr PriceBand kScenarioBand{1, 1000};
// A new, empty book; Book B gets `band` (the instrument's), Book A has none.
template <class B>
B make_book(PriceBand band = kScenarioBand) {
  if constexpr (std::is_same_v<B, ArrayBook>) {
    return ArrayBook(band);
  } else {
    (void)band;
    return B{};
  }
}
template <class B>
constexpr const char* book_name() {
  return std::is_same_v<B, ArrayBook> ? "Book B (ArrayBook)" : "Book A (MapBook)";
}
}  // namespace lob::test
