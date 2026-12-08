#pragma once
#include <strings.h>
#include <string>
#include <string_view>
namespace FsHelpers {
inline bool checkFileExtension(std::string_view s, std::string_view suffix){return s.size()>=suffix.size() && !strncasecmp(s.data()+s.size()-suffix.size(),suffix.data(),suffix.size());}
inline bool hasEpubExtension(std::string_view s){return checkFileExtension(s,".epub");}
inline bool hasTxtExtension(std::string_view s){return checkFileExtension(s,".txt");}
inline bool hasMarkdownExtension(std::string_view s){return checkFileExtension(s,".md");}
inline bool hasJpgExtension(std::string_view s){return checkFileExtension(s,".jpg") || checkFileExtension(s,".jpeg");}
inline bool hasPngExtension(std::string_view s){return checkFileExtension(s,".png");}
inline std::string getFileNameWithoutExtension(std::string_view s){return std::string(s.substr(0,s.rfind('.')));}
}
