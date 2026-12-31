#include "../../gpu/shadps4/video_core/renderer_vulkan/gow223_batch.h"
#include <cassert>
#include <cstring>
extern "C" uint64_t XXH3_64bits(const void*,size_t);
int main(int argc,char**argv) {
    assert(argc==2);
    std::filesystem::path input(argv[1]);
    unsigned count=0;
    for(auto& file:std::filesystem::directory_iterator(input)) {
        if(file.path().extension()!=".key" || file.file_size()!=1612)continue;
        std::vector<uint8_t> data(1612);
        std::ifstream in(file.path(),std::ios::binary);
        assert(in.read(reinterpret_cast<char*>(data.data()),data.size()));
        const auto tag=XXH3_64bits(data.data()+8,352);
        assert(Gow223::Stage229(data,tag));
        ++count;
    }
    std::printf("%u staged\n",count);
}
