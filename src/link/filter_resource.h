#pragma once

#include <string_view>

// Only the two bundled artwork volumes may bypass the SVG document folder.

inline size_t filter_volume_prefix(std::string_view Path)
{
   using namespace std::literals;
   if (Path.starts_with("environments:")) return "environments:"sv.size();
   if (Path.starts_with("patterns:")) return "patterns:"sv.size();
   return 0;
}

inline bool safe_filter_path(std::string_view Path)
{
   Path.remove_prefix(filter_volume_prefix(Path));
   if (Path.empty() or Path.starts_with('/') or Path.starts_with('\\') or
       (Path.find(':') != std::string_view::npos) or (Path.find('\0') != std::string_view::npos)) return false;

   while (not Path.empty()) {
      const auto separator = Path.find_first_of("/\\");
      if (Path.substr(0, separator) IS "..") return false;
      if (separator IS std::string_view::npos) break;
      Path.remove_prefix(separator + 1);
   }
   return true;
}
