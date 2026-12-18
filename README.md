# 模拟地球 v0.2 (Simulate Earth)

一个基于 **C++20 + Vulkan** 的实时地球渲染程序：太空视角、球体曲率、大气散射、地表 PBR、体积云与 HDR 星空全部在同一条 GPU 渲染流程中实时计算。

> 大气 LUT 由 GPU compute shader 生成，最终大气、昼夜分割线、limb glow 与云层都在 GPU shader 中计算——不是预渲染视频，也不是单张发光贴图。

![Realtime Earth / Vulkan](docs/render_check.png)

## 下载与运行（推荐）

前往 [Releases 页面](https://github.com/MaiXiang-LuoYu/Simulate-Earth/releases) 下载 **模拟地球v0.2** 中提供的可运行压缩包，解压后双击 `启动模拟地球.bat` 即可。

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

地球会自西向东缓慢自转，星空以更慢的速度独立漂移，云层相对地表缓慢移动并持续变化。

## 主要功能

- Vulkan 1.x + GLFW 窗口与交换链
- Bruneton 风格大气参数化：透射率 / 单次散射 / 多次散射 LUT 均由 GPU compute 生成
- Rayleigh 散射、Mie 散射、臭氧吸收与相函数
- GGX 地表 PBR：陆地粗糙度、海洋 Fresnel 镜面反射
- 体积云 ray marching：多尺度噪声、丝缕状分布、双层垂直结构与高度着色，云层独立旋转漂移
- HDR 星空：程序化生成的六面 Radiance cubemap，包含银河、尘埃暗隙与部分星星的随机闪烁
- 柔和昼夜分割线、地球边缘 limb glow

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
4. 绘制大气球壳，沿视线积分大气密度并采样 Rayleigh/Mie LUT。
5. 绘制带深度的地球 PBR 球体。
6. 绘制云层球壳，在云体内实时 ray marching 并做地球深度测试。

## 物理近似边界

这是可扩展的实时工程骨架，不是严格的生产级 Bruneton 参考实现。为控制启动时间与显存，当前实现包含以下近似：光谱压缩为 RGB 三通道、Mie 主能量存于散射 LUT alpha 通道、3D 散射 LUT 采用简化参数化、多次散射为单轮 GPU 近似。当前交换链为 sRGB 颜色附件，片元阶段直接输出线性近似值，尚无独立 HDR 中间目标与 tone mapping pass。

## 版本

- **v0.2**（当前）：星空银河与闪烁、体积云丝缕化与独立旋转、拖动旋转地球 / Alt 拖动旋转视角、可迁移免部署运行包。
