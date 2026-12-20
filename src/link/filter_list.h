#pragma once

#include <string_view>

// Vector.Filter accepts one bare reference or a list of whitespace-separated url(#...) references.  Pass the
// original spelling and the unwrapped name to the visitor, including any spaces or parentheses in query values.

template<class Visitor>
inline bool visit_filter_list(std::string_view Value, Visitor Visit)
{
   constexpr std::string_view spaces = " \t\r\n\f";
   auto start = Value.find_first_not_of(spaces);
   if (start IS Value.npos) return true;
   Value = Value.substr(start, Value.find_last_not_of(spaces) - start + 1);
   if (Value IS "none") return true;

   if (not Value.starts_with("url(")) {
      auto name = Value.starts_with('#') ? Value.substr(1) : Value;
      return (not name.empty()) and (name.find_first_of(spaces) IS name.npos) and Visit(Value, name);
   }

   while (not Value.empty()) {
      if (not Value.starts_with("url(#")) return false;
      size_t depth = 1, end = 5;
      for (; (end < Value.size()) and depth; end++) {
         if (Value[end] IS '(') depth++;
         else if (Value[end] IS ')') depth--;
      }
      if (depth or (end <= 6) or (not Visit(Value.substr(0, end), Value.substr(5, end - 6)))) return false;
      if (end IS Value.size()) break;
      start = Value.find_first_not_of(spaces, end);
      if (start IS end) return false;
      Value.remove_prefix(start);
   }
   return true;
}
