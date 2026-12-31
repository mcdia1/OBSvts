# Android 离线面捕与 Live2D 开发版

本次改动基于 [Keee7/OBS-for-Android](https://github.com/Keee7/OBS-for-Android) 的 main 提交 `52977834bf45ff84fcb53f624bab0d1d68d12158`。仓库默认包名为 `com.obsproject.studio`，最低 API 29、目标 API 35、编译 API 36，架构为 arm64-v8a。图形后端为 libobs-opengl 的 Android EGL / OpenGL ES。模型原尺寸上传核验需要 GLES 3.1 或更高版本。

**0.5.4 为测试版本，尚未通过真机录制验收。** 首要验收仍是切到游戏后 Camera2 连续产生新帧。安装后可先做下面的无模型测试。

## 构建与资源

按 [BUILDING_CN.md](BUILDING_CN.md) 安装完整工具链和依赖。默认构建含模型目录扫描、透明测试图、独立 Camera2 验证和 MediaPipe Tasks Vision 0.10.26，未附带 Cubism Core、推理文件或角色资源。构建阶段需要获取 Gradle 依赖。运行时的面捕与模型读取均使用本地文件。

需要加载真实模型时，请先核实 OBS 的 GPL、Cubism SDK、推理模型及角色资源的授权和分发条件。使用已获授权且与 **Cubism Native 5-r.6** 匹配的本地 SDK，构建时设置环境变量，或在 CMake 配置时传入同名路径变量。

```sh
export OBS_CUBISM_SDK=/absolute/path/to/CubismSdkForNative
bash scripts/ci-build-android.sh
```

也可按[独立模块构建说明](scripts/cubism-android/README.md)在本地为同一版本的测试 APK 编译可选渲染库。

SDK 根目录应包含 `Core/include/Live2DCubismCore.h`、`Core/lib/android/arm64-v8a/libLive2DCubismCore.a`、`Framework/CMakeLists.txt` 和 `Framework/src/Rendering/OpenGL/Shaders/StandardES/`。默认构建遇到真实模型会提示缺少 SDK 并禁用应用操作。切换 SDK 路径时应刷新 CMake 缓存。打包前请按仓库说明设置开发签名。

首次启动和回到前台时自动检查并创建 Live2DModels。进入「设置」左栏顶部的「Live2D 模型选择」，或打开 Live2D 来源属性中的「Live2D 模型选择与面捕设置」。两处使用同一个选择页。存储不可用时，恢复存储后点击「重新扫描」。Android 11 及以上系统的部分文件管理器会隐藏 Android/data。

页面顶部显示当前安装包能否加载 Cubism。公开测试包保留透明测试图和扫描功能。使用已授权 SDK 构建的版本会显示「Cubism Native 已就绪」。可选的 ARM64 模块只从随 APK 签名安装的原生库加载，模型目录仅存放资源。

以页面显示的实际路径为准，应用通过 `getExternalFilesDir(null)` 读取当前安装包自己的目录。更改 applicationId、使用工作资料或多用户时路径会变化。卸载或清空数据前要备份模型和推理文件。

```text
/storage/emulated/0/Android/data/com.obsproject.studio/files/
├── face_landmarker.task
└── Live2DModels/
    └── 角色名/
        ├── avatar.moc3
        ├── avatar.model3.json
        └── textures/high/
            ├── texture_00.png
            └── texture_01.png
```

文件名和目录仅作示例。使用完整的自有模型包，保留原有层次。清单中的 FileReferences.Moc 指向核心，Textures 数组决定绑定顺序。支持中文、空格、同目录多个模型及多份清单。清单缺失时不会猜测贴图顺序。每张 PNG 的宽和高都必须在 4096 至 8192 像素之间（含边界），支持矩形。列表显示各边最大值，点击带警告的模型可查看具体不合格文件。普通 PNG 按 128 行分块解码上传，交错 PNG 需要完整的解码缓冲。每张 8192² RGBA8 贴图约占 256 MiB，七张约 1.75 GiB，切换时旧模型也会保留到确认成功。设备内存不足或超出 GPU 上限时请改用较小的合规贴图。面捕优先使用上图所示的 [Face Landmarker 模型](https://ai.google.dev/edge/mediapipe/solutions/vision/face_landmarker/android)，外部文件不存在时加载 APK 内的 `assets/face_landmarker.task`。默认构建需要自行提供文件。已内置推理模型的测试包可直接离线使用。若以前放入的文件损坏，请移走后重试。

## 渲染分辨率与自动面捕

- 「模型渲染边长」控制实际方形渲染纹理，支持手动输入 256 至 4096 px，默认 1920 px。选中模型并等待首帧生成，点击「确认应用」保存。1920 × 1080 画布可先用 1920，近景再试 2560 或 4096。较大尺寸会增加显存、功耗和渲染时间。OBS 来源仍采用 768 × 768 逻辑坐标以保持原位置和缩放。检查画质时先使用默认混合和普通变换缩放，裁剪或显式缩放滤镜可能触发按逻辑尺寸转绘。
- 「模型启用时自动打开前摄实时面捕」默认开启。确认应用真实模型后授予相机权限，在主场景查看实时效果。模型页棋盘格只显示首帧。无需添加内置摄像头。若已添加，普通 SDR 前摄在设备支持时可共享，但可见的相机来源仍会输出真人画面。只需角色时请隐藏或移除相机来源。
- 关闭自动面捕、切到测试图或退出选择页后场景中没有活动的 Live2D 来源时会停止自动采集。无面捕录制和直播时，退到后台也会停止自动采集。只要真实模型在当前场景中启用，回到前台即恢复。相机错误或手动停止后，可关闭再开启自动面捕以重试。
- 状态显示正在追踪但表情不动时，检查模型参数绑定。支持标准 Cubism ID 和旧版 `PARAM_*`，非标准 ID 需要手动选择后重新确认应用。校准、诊断使用独立会话。

## 先验证后台相机

`ObsFaceCapture` 在前台服务完成类型更新后打开前摄，通过独立的 ImageReader 向 MediaPipe 提供相机帧。分析流不会创建 OBS 视频源，也不需要悬浮窗权限。普通相机源仍在 Hidden/Suspended 后释放自己的输出。

1. 连接待测手机，先开始记录日志。仅此验证步骤需要 ADB，录制本身无需电脑。
   ```sh
   adb logcat -v raw -s OBS-face:I > face.log
   ```
2. 在模型选择页点击「无模型后台相机验证」。允许相机权限后，若有提示再点一次。确认前台帧号增长，等待约 5 秒。
3. 保持页面打开，直接切到游戏，持续至少 10 分 5 秒。切回 OBS 后再往返四次，每次在前、后台各停留至少 5 秒。不要按页面的「返回」，它会结束采集。
4. 点「停止采集」或从通知停止诊断。等到 stop 日志后结束 logcat，执行下列命令。
   ```sh
   python3 scripts/tests/check-android-face-capture.py face.log
   ```
5. 检查前台服务类型、传感器时间戳、帧计数、断档和五次往返。记录手机、系统、游戏和相机占用指示是否消失。日志程序无法判断后台运行的是哪款游戏，也不能识别隐私开关造成的黑帧。

## 场景与录制

1. 如需录制游戏，添加屏幕捕获源并完成 Android 授权。仅录制角色时无需投屏。需要游戏声音时启用允许采集的内部音频，需要人声时添加麦克风并授权。使用 OBS 现有的硬件 H.264 和混合 MP4 输出。应用不强制修改用户原来的输出格式、编码器、帧率或音频路由。
2. 可先在模型选择页选择「透明测试图 → 确认应用 → 添加到当前场景」。它在场景右下角显示一个朝上的箭头，可检查方向、透明背景和叠加顺序。此操作会把当前选择切换为测试图并关闭面捕。再点添加不会在同一场景重复创建。游戏窗口不应出现人物、箭头或相机预览。
3. 接入 SDK 后，点「重新扫描」选择候选项。棋盘格显示一次性读取的首帧，滑块用于放大检查。可展开参数绑定，将标准通道改为实际参数 ID 或禁用，并选择手动锁定表情。首帧就绪后点击固定底栏的「确认应用」，首次使用再点「添加到当前场景」。应用后复用预览纹理，已有来源共享新模型，保留场景变换。返回会释放未应用候选。重启时核对保存的清单和核心相对路径，不会自动换成其他模型。
4. 检查面捕状态并在主场景试眨眼、张嘴和转头。如需校准，点「校准当前模型」，按提示保持两秒、闭双眼、张嘴、向两侧转头。完成后停止校准采集，自动面捕会恢复。校准按清单保存。默认使用 CPU，可另测 GPU。保守模式请求 320×240 / 15 FPS、人物 24 FPS，均衡模式请求 640×480 / 20 FPS、人物 30 FPS。渲染边长独立设置。摄像头实际尺寸以设备支持为准。
5. 从可见的 OBS 页面开始录制。若系统要求权限，完成授权后再次点击录制。出现「面捕和人物画面已就绪」后再切到游戏。面捕线程只保留一个在途推理输入，掉脸后先保持 300 毫秒，再用 500 毫秒回到中立。相机异常时录屏继续，角色可待机。投屏被撤销时请求停录。停录时若没有直播或回放缓存共享投屏会话，将释放投屏授权。
6. 通过 OBS 或通知停止录制。回放检查开头和结尾的声音同步、透明边缘和旋转后的场景位置。若应用禁止内部音频捕获，应单独记录。检查全片没有真人画面。

## 验证记录

从仓库根目录运行以下主机测试。依赖 JDK 21、C++17、pkg-config、Qt 6 Core / Gui / Widgets / Concurrent、SIMDe、libpng、Mesa EGL 和 GLES 开发包。

```sh
python3 scripts/tests/live2d-models/run.py
python3 scripts/tests/live2d-renderer/run.py
python3 scripts/tests/live2d-textures/run.py
python3 scripts/tests/live2d-signals/run.py
python3 scripts/tests/test-android-face-capture.py
python3 scripts/tests/test-android-camera-sharing.py
python3 scripts/tests/check-android-face-capture.py --self-test
python3 scripts/tests/test-android-settings-lazy.py
```

| 本次检查 | 结果与边界 |
| --- | --- |
| Qt 6.8.2 主机测试 | 目录、贴图索引、越界、恢复与错误提示测试通过。离屏 Qt 对话框测试覆盖空目录、应用、取消。模拟 OBS 纹理对象验证失败回滚及连续十次切换释放。 |
| Mesa llvmpipe GLES 3.2 | 实际 PNG 解码、上传、边缘像素回读、预乘 Alpha 和 GL 状态恢复通过。覆盖 4096² 交错 PNG、8192×4097、两张同时驻留的 8192²、截断文件及 4095 和 8193 越界拒绝。 |
| JDK 21 | 通道映射前的滤波、丢脸恢复、五步校准、坏配置回退测试通过。Camera2 生命周期使用测试替身，日志检查使用合成数据。 |
| 原有设置页 | 10 项静态检查、12 项状态机回归检查通过。Qt 6.12.1 Gradle 模板重复注入依赖检查通过。 |
| Android 编译检查 | GitHub Actions 构建 0.5.2（46）。本地使用 NDK r30、Qt 6.12.1 和 Cubism Native 5-r.6 的真实 ARM64 Core 编译可选渲染库，带库测试包通过签名、16 KB 对齐、结构、JNI 和原生符号检查。 |
| Cubism Native 5-r.6（0.5.2 基线） | Linux Core 和 Mesa GLES 离屏测试覆盖 SDK 中的 8 个样例，检查彩色像素、透明背景、模拟参数变化与 GL 状态恢复。0.5.4 另测了旧式参数自动绑定、1920 和 4096 渲染及 1567 自定义边长。测试替身提供 OBS 纹理，样例未打包。 |

未连接 Android 设备。真机模型显示、遮罩、校准轴向、飞行模式推理、后台十分钟、通知停录、投屏撤销、音画同步及 MP4 封装均待验证。当前预览为待机首帧，未实现持续播放预览、VTS 配置导入、热降级或 EGL 上下文丢失后的自动资源重建。

在 Adreno 725 上分别运行仅游戏、游戏加录屏、游戏加录屏和面捕三组，每组 30 分钟，分冷机和末五分钟统计。记录游戏帧时间、录像掉帧率、推理与采集到角色纹理延迟 P95、峰值内存和温度。当前日志只给出采样时间、推理回调耗时和渲染帧数，无法据此推断完整端到端 P95。目标掉帧率低于 1%、延迟 P95 低于 150 毫秒，均未实测。
