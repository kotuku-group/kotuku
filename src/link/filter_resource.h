#pragma once

#include <string>
#include <string_view>

// An SVG image keeps its ID as a paint.  The rectangle that draws it for feImage needs a separate scene key.

inline std::string filter_source_alias(std::string_view Name)
{
   return std::string(Name) + "~source";
}

// Only the two bundled artwork volumes may bypass the SVG document folder.

inline size_t filter_volume_prefix(std::string_view Path)
{
   using namespace std::literals;
   if (Path.starts_with("environments:")) return "environments:"sv.size();
   if (Path.starts_with("patterns:")) return "patterns:"sv.size();
   return 0;
}

// True if File names an SVG document by its extension.

inline bool filter_svg_file(std::string_view File)
{
   auto ends_with = [&](std::string_view Suffix) {
      if (File.size() < Suffix.size()) return false;
      for (size_t i = 0; i < Suffix.size(); i++) {
         char ch = File[File.size() - Suffix.size() + i];
         if ((ch >= 'A') and (ch <= 'Z')) ch += 'a' - 'A';
         if (ch != Suffix[i]) return false;
      }
      return true;
   };
   return ends_with(".svg") or ends_with(".svgz");
}

// Returns the length of the file part of Path.  An SVG document may be followed by a parameter query string, as in
// "tile.svg?colour=red", which is excluded.  As in the SVG module, a '?' is only a separator when the text that
// precedes it names an SVG file.

inline size_t filter_file_length(std::string_view Path)
{
   for (auto q = Path.find('?'); q != std::string_view::npos; q = Path.find('?', q + 1)) {
      if (filter_svg_file(Path.substr(0, q))) return q;
   }
   return Path.size();
}

// True if Path refers to a file in the document folder or a bundled volume.  Only the file part is checked, so the
// parameter query of an SVG document may contain any character.

inline bool safe_filter_path(std::string_view Path)
{
   Path = Path.substr(0, filter_file_length(Path));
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
