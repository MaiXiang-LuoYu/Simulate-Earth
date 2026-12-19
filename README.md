# 模拟地球 v0.3 (Simulate Earth)

一个基于 **C++20 + Vulkan** 的实时地球渲染程序：太空视角、球体曲率、大气散射、地表 PBR、体积云与 HDR 星空全部在同一条 GPU 渲染流程中实时计算。

> 大气 LUT 由 GPU compute shader 生成，最终大气、昼夜分割线、limb glow 与云层都在 GPU shader 中计算——不是预渲染视频，也不是单张发光贴图。

![Realtime Earth / Vulkan](docs/render_check.png)

## 下载与运行（推荐）

前往 [Releases 页面](https://github.com/MaiXiang-LuoYu/Simulate-Earth/releases) 下载 **模拟地球v0.3** 中提供的可运行压缩包，解压后双击 `启动模拟地球.bat` 即可。

**无需部署开发环境**：不需要安装 CMake / Ninja / Vulkan SDK / Visual Studio，也不需要管理员权限。程序所需的运行库、贴图、着色器和星空数据都已随包携带。

### 系统要求

- Windows 10 / 11，64 位
- 支持 Vulkan 1.1+ 的显卡驱动（NVIDIA / AMD / Intel 均可）

> 显卡驱动属于硬件厂商提供的系统组件，无法随程序打包。启动脚本会自动探测已注册的 Vulkan ICD；若系统未注册，会自动搜索常见驱动目录并配置。

## 操作

| 操作 | 效果 |
| --- | --- |
| 鼠标左键拖动 | 旋转地球本身 |
| `Alt` + 左键拖动 | 旋转观察视角（相机） |
| 滚轮 / `W` / `S` | 缩放 |
| `Esc` | 退出 |

拖拽采用「抓取式」映射：**往哪个方向拖，地球就往哪个方向转**，普通拖拽与 `Alt` 拖拽的四个方向都已实测校正。

地球会缓慢自转，星空以更慢的速度独立漂移，云层相对地表缓慢移动并持续变化。

### 可选命令行参数

默认行为与之前完全一致，以下参数仅用于自检与调试：

| 参数 | 作用 |
| --- | --- |
| `--cloud-scale <0.25..1>` | 云层缓冲分辨率倍率，默认 `0.5`（半分辨率）。设为 `1.0` 云边缘最锐利 |
| `--capture <file.bmp>` | 把第 N 帧回读成图片后退出（配合 `--capture-frame N`，默认 30） |
| `--bench <帧数>` | 解除垂直同步上限并输出 GPU 时间戳平均耗时 |
| `--fixed-dt <秒>` | 固定时间步长，保证多次运行画面可复现 |
| `--no-spin` / `--no-clouds` | 关闭自动自转 / 关闭云层 |

## 主要功能

- Vulkan 1.x + GLFW 窗口与交换链
- Bruneton 风格大气参数化：透射率 / 单次散射 / 多次散射 LUT 均由 GPU compute 生成
- Rayleigh 散射、Mie 散射、臭氧吸收与相函数
- GGX 地表 PBR：陆地粗糙度、海洋 Fresnel 镜面反射
- 体积云 ray marching：多尺度噪声、丝缕状分布、双层垂直结构与高度着色，云层独立旋转漂移
- HDR 星空：程序化生成的六面 cubemap（RGB9E5 共享指数格式），包含银河、尘埃暗隙与部分星星的随机闪烁
- 柔和昼夜分割线、地球边缘 limb glow
- 行星轮廓解析抗锯齿：球面求交 + `fwidth` 覆盖率，边缘无毛边

## v0.3 性能

同一台机器、1440×900、固定时间步长、400 帧平均的 GPU 时间戳实测：

| | GPU 帧耗时 | 显存 |
| --- | --- | --- |
| v0.2 | 2.81 ms | 153.9 MB |
| **v0.3** | **0.55–0.64 ms** | **122.0 MB** |

约 **4.4–5 倍**的帧耗时下降，显存降到原来的 79%（其中星空 cubemap 从 96 MB 降到 24 MB）。

主要手段：

- 绘制顺序改为 **星空 → 地球 → 大气 → 云层合成**，云层与大气改为独立离屏通道并做提前剔除
- 云场噪声预烘焙为 192³ 贴图，一次采样取代原来的三次采样
- 云层步进加入空域跳过（探测点云量为零直接 `discard`）
- 大气步进 48 → 16 步并加入 interleaved gradient noise 抖动
- 云层半分辨率离屏渲染 + Catmull-Rom 上采样
- 旋转 / 风 / 太阳方向在循环外预计算为矩阵
- 地表贴图使用 mip 链 + 各向异性过滤
- 星空 cubemap 改用 RGB9E5 共享指数 HDR 格式
- 默认呈现模式为 FIFO（垂直同步），减少无谓的重复呈现

## 目录结构（可运行包）

```text
模拟地球/
  realtime_earth.exe          主程序
  vulkan-1.dll                Vulkan 加载器
  MSVCP140.dll / VCRUNTIME140*.dll   VC++ 运行库
  assets/
    earth/                    地表反照率、法线、粗糙度、云量贴图
    noise/                    3D 云噪声体
    stars/                    星空六面 HDR
  shaders/                    已编译的 SPIR-V（运行时加载）
  启动模拟地球.bat             一键启动
  README.md / README.txt      说明文档
  源码/                       完整 C++ 与 GLSL 源码
```

## 从源码构建

需要 Vulkan SDK、CMake 3.24+、C++20 编译器与 GLFW。若系统无 GLFW CMake 包，工程会通过 FetchContent 获取 GLFW 3.4。`glslc` 需来自 Vulkan SDK 并位于 `PATH` 或 `VULKAN_SDK/Bin`。

```powershell
cmake -S . -B build -G Ninja
cmake --build build
build/realtime_earth.exe
```

## 渲染顺序

1. 初始化 Vulkan、交换链、颜色/深度附件与描述符集。
2. 创建 2D/3D LUT storage image，运行 `transmittance.comp`、`scattering.comp`、`multiple_scattering.comp`，用 pipeline barrier 保证写入可见。
3. 绘制 HDR 星空全屏三角形。
4. 绘制带深度的地球 PBR 球体，轮廓处用解析覆盖率做预乘 alpha 混合。
5. 绘制大气球壳，沿视线积分大气密度并采样 Rayleigh/Mie LUT（命中行星的射线提前剔除）。
6. 在半分辨率离屏目标中绘制云层球壳，在云体内实时 ray marching。
7. 把云层缓冲以 Catmull-Rom 上采样合成回主画面。

## 物理近似边界

这是可扩展的实时工程骨架，不是严格的生产级 Bruneton 参考实现。为控制启动时间与显存，当前实现包含以下近似：光谱压缩为 RGB 三通道、Mie 主能量存于散射 LUT alpha 通道、3D 散射 LUT 采用简化参数化、多次散射为单轮 GPU 近似。当前交换链为 sRGB 颜色附件，片元阶段直接输出线性近似值，尚无独立 HDR 中间目标与 tone mapping pass。

## 版本

- **v0.3**（当前）：性能优化（GPU 帧耗时约 1/4.7、显存 -21%）、拖拽方向校正、行星轮廓与云层临边抗锯齿、云层分辨率开关。
- **v0.2**：星空银河与闪烁、体积云丝缕化与独立旋转、拖动旋转地球 / Alt 拖动旋转视角、可迁移免部署运行包。
