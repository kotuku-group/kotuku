#pragma once

#include <string>
#include <string_view>

// Returns the conventional ID of a collection asset's public definition, which is derived from its location.  For
// example, 'patterns:Gradients/Sunset.svg' has the ID 'pidGradientsSunset'.

inline std::string asset_id(std::string_view Prefix, std::string_view Path)
{
   if (auto volume = Path.find(':'); volume != std::string_view::npos) Path.remove_prefix(volume + 1);
   if (auto ext = Path.rfind('.'); ext != std::string_view::npos) Path.remove_suffix(Path.size() - ext);

   auto sep = Path.find_last_of("/\\");
   if ((sep != std::string_view::npos) and (sep > 0)) sep = Path.find_last_of("/\\", sep - 1);
   else sep = std::string_view::npos;
   if (sep != std::string_view::npos) Path.remove_prefix(sep + 1);

   std::string id(Prefix);
   for (auto c : Path) {
      if ((c != '/') and (c != '\\')) id.push_back(c);
   }
   return id;
}
