#pragma once

#include <string_view>

// Return the position of the first painter separator that is not enclosed by brackets, or the end of the string.

inline std::size_t find_painter_separator(std::string_view IRI)
{
   int depth = 0;
   for (std::size_t i = 0; i < IRI.size(); i++) {
      if (IRI[i] IS '(') depth++;
      else if ((IRI[i] IS ')') and (depth > 0)) depth--;
      else if ((depth IS 0) and ((IRI[i] IS ';') or (IRI[i] IS ','))) return i;
   }
   return IRI.size();
}
