# 本地构建 Cubism Native 5-r.6 可选渲染库

用于已取得相应授权的本地 Android ARM64 测试。常规全量构建可直接使用仓库根目录的 [Live2D 构建说明](../../LIVE2D_ANDROID_CN.md)。本目录提供单独编译渲染库的方式，SDK 和样例请保留在仓库之外。

使用相同源码、Qt 6.12.1、NDK r30、共享 libc++ 和应用包内的 libobs。模块与主程序共用 C++ 数据结构，请勿跨版本混用。先从当前版本的基础 APK 提取 lib/arm64-v8a 下的库到单独的目录。设置以下环境变量后在仓库根目录运行。

- `APK_LIBS` 指向放有 liblibobs.so 和 Qt 共享库的目录。
- `NDK`、`QT_ANDROID`、`OBS_CUBISM_SDK` 分别指向 NDK、Qt 的 android_arm64_v8a 和 SDK 解压根目录。
- `RCC` 是 Qt 宿主的 libexec/rcc 绝对路径。`SIMDE_INCLUDE` 指向包含 simde 目录的头文件根路径。

```sh
cmake -S scripts/cubism-android -B build-cubism -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=Release
cmake --build build-cubism
```

将生成的 libobs_cubism.so 以不压缩方式放入待签名 APK 的 lib/arm64-v8a 目录，附带 Core 和 Framework 的许可说明。先运行 zipalign 的 16 KB 对齐，再用 apksigner 签名和验证。应用只从安装包加载该库。进入「Live2D 模型选择」确认显示「Cubism Native 已就绪」。不要将 SDK、测试模型或未确认分发授权的安装包推送到公共仓库。
