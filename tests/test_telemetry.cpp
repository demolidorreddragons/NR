#include "pne/telemetry.hpp"
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
int main() {
 const auto dir=std::filesystem::temp_directory_path()/"pne-telemetry-test";
 std::error_code ec; std::filesystem::remove_all(dir,ec);
 pne::telemetry::Writer writer(dir.string().c_str());
 assert(writer.start() && writer.active());
 assert(writer.append_present({1000,1000,0x43555341,1}));
 assert(writer.append_present({1016,1000,0x43555341,0}));
 std::vector<std::uint8_t> rgba={255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,255};
 auto bmp=(dir/"frame.bmp").string();
 assert(writer.write_rgba8_bmp(bmp.c_str(),rgba.data(),2,2,8));
 // Flush is batched (every 60 lines), not per frame: after 70 more
 // appends at least the first batch must be on disk before stop().
 for(int i=0;i<70;++i) assert(writer.append_present({2000+(uint64_t)i*16,1000,0x43555341,0}));
 {
  std::ifstream partial(dir/"frametimes.csv");
  std::string text((std::istreambuf_iterator<char>(partial)),{});
  size_t lines=0; for(char c:text) if(c=='\n') ++lines;
  assert(lines>=61);
 }
 writer.stop(); assert(!writer.active());
 std::ifstream csv(dir/"frametimes.csv"); std::string s((std::istreambuf_iterator<char>(csv)),{});
 assert(s.find("frametime_ms")!=std::string::npos && s.find("16.000000")!=std::string::npos);
 { size_t lines=0; for(char c:s) if(c=='\n') ++lines; assert(lines==73); }
 std::ifstream image(bmp,std::ios::binary); char sig[2]{}; image.read(sig,2);
 assert(sig[0]=='B'&&sig[1]=='M'); image.seekg(0,std::ios::end); assert(image.tellg()==70);
 std::filesystem::remove_all(dir,ec);
}