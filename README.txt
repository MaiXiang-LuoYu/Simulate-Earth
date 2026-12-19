========================================
模拟地球 v0.3 - 可迁移运行包
========================================

【如何运行】
双击本目录下的 "启动模拟地球.bat" 即可。
不需要安装 CMake、Ninja、Vulkan SDK、Visual Studio，也不需要管理员权限。
整个 "模拟地球" 文件夹可以整体复制到任意 Windows 10/11 x64 主机上运行。

【操作方式】
- 鼠标左键拖动：旋转地球本身
- Alt + 左键拖动：旋转观察视角（相机）
- 滚轮 / W / S：缩放
- ESC：退出
拖拽为「抓取式」：往哪个方向拖，地球就往哪个方向转，不会反向。

【可选命令行参数】（默认都不启用，不影响正常运行）
- --cloud-scale <0.25..1>  云层缓冲分辨率倍率，默认 0.5；设为 1.0 云边缘最锐利
- --capture <文件.bmp>     把第 N 帧回读成图片后退出（配合 --capture-frame N）
- --bench <帧数>           解除垂直同步上限并输出 GPU 平均耗时
- --fixed-dt <秒>          固定时间步长
- --no-spin / --no-clouds  关闭自动自转 / 关闭云层

【系统要求】
- Windows 10 / 11，64 位
- 支持 Vulkan 1.1 以上的显卡驱动（NVIDIA / AMD / Intel 均可）
  说明：显卡驱动属于硬件厂商提供的系统组件，无法随程序打包。
  启动脚本会自动探测本机已注册的 Vulkan ICD；如果没有注册，会搜索常见的
  驱动目录（DriverStore 等）并自动设置 VK_ICD_FILENAMES，无需手动配置。
- 若目标主机连显卡驱动都没有安装，程序会提示 "No Vulkan ICD found"，
  此时先安装显卡厂商的官方驱动即可，无需重新部署本项目开发环境。

【目录结构】
  realtime_earth.exe   主程序
  vulkan-1.dll         Vulkan 加载器（随包携带，避免目标机缺失）
  MSVCP140.dll         VC++ 运行库（随包携带）
  VCRUNTIME140.dll     VC++ 运行库（随包携带）
  VCRUNTIME140_1.dll   VC++ 运行库（随包携带）
  assets/              地球贴图、云层覆盖率、3D 噪声体、星空六面 HDR
  shaders/             已编译的 SPIR-V 着色器（程序运行时直接加载）
  启动模拟地球.bat      一键启动脚本（自动探测显卡驱动 ICD）
  源码/                完整源代码与 GLSL 着色器源文件，供查阅或修改
    CMakeLists.txt
    src/
    shaders/
    README.md

【关于源码】
源码目录仅用于查看和二次开发。若要在新主机上重新编译，需要额外安装
CMake、Ninja、MSVC 与 Vulkan SDK，并使用原始的 build_driver.py 流程；
仅运行程序不需要这些工具。

【常见问题】
1. 双击后闪退或提示 "No Vulkan ICD found"
   -> 安装显卡官方驱动；部分精简版系统未注册 ICD，脚本已自动兜底搜索。
2. 画面全黑
   -> 确认显卡支持 Vulkan，并在设备管理器中启用显卡。
3. 窗口能开但看不到地球
   -> 请确认本目录下 assets 与 shaders 文件夹完整，不要单独移动 exe。
4. 想调整转速
   -> 源码/src/main.cpp 顶部的 EARTH_SPIN / STAR_SPIN 常量；
      shaders/cloud.frag 中的 time * 0.02 控制云层漂移速度。
      修改后需要重新编译才会作用到程序。
5. 云边缘看起来偏软
   -> 用 --cloud-scale 0.75 或 1.0 启动，GPU 耗时只增加约 0.2-0.5 ms。

========================================
