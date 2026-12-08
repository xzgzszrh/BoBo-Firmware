#pragma once
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
namespace fs = std::filesystem;
struct HalFile {
  fs::path path;
  std::fstream file;
  fs::directory_iterator next;
  HalFile()=default;
  explicit HalFile(fs::path p, bool write=false):path(std::move(p)) {
    if (!isDirectory()) file.open(path, std::ios::binary | (write ? std::ios::out|std::ios::trunc : std::ios::in));
  }
  explicit operator bool() const {return !path.empty() && (isDirectory() || file.is_open());}
  bool isDirectory() const {return fs::is_directory(path);}
  void rewindDirectory(){next=fs::directory_iterator(path);}
  HalFile openNextFile(){if(next==fs::directory_iterator{}) return {};auto p=next->path();++next;return HalFile(p);}
  size_t getName(char* out,size_t n){return std::snprintf(out,n,"%s",path.filename().c_str());}
  size_t fileSize() const {return isDirectory()?0:fs::file_size(path);}
  size_t fileSize64() const {return fileSize();}
  bool seek(size_t pos){file.clear();file.seekg(pos);return !!file;}
  int read(void* p,size_t n){file.read((char*)p,n);return file.gcount();}
  size_t write(const void* p,size_t n){file.write((const char*)p,n);return file?n:0;}
  bool close(){file.close();return !file.fail();}
};
struct HostStorage {
  bool failPublish=false;
  HalFile open(const char* p){return HalFile(p);}
  bool openFileForRead(const char*,const std::string& p,HalFile& f){f=HalFile(p);return !!f;}
  bool openFileForWrite(const char*,const std::string& p,HalFile& f){f=HalFile(p,true);return !!f;}
  bool exists(const char* p){return fs::exists(p);}
  bool remove(const char* p){return fs::remove(p);}
  bool replaceFile(const char* from,const char* to){return !failPublish && !std::rename(from,to);}
};
inline HostStorage Storage;
