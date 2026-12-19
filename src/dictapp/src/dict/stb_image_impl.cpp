// stb_image 的实现体。单独一个编译单元是为了给它挂 -w —— 单头文件解码器自带一
// 大堆 -Wunused / -Wsign-compare,我们不改 vendor 代码,也不想被它的警告淹掉自己
// 文件里的警告。别的文件只 include <stb_image.h> 拿声明。

// 解码器范围:只留词典里真出现过的几种(11 万 PNG / 6800 JPEG / 1300 GIF /
// 770 BMP)。stb 支持的全开会让设备镜像白胖一圈,而这几类之外一张都没有。
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
