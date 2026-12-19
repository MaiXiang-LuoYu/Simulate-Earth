# Realtime Earth / Vulkan

这是一个 C++20 + Vulkan 的实时地球渲染骨架，目标是把太空视角、球体曲率、大气散射、地表 PBR、体积云和 HDR 星空放进同一条 GPU 渲染流程。

当前代码包含：

- Vulkan 1.x + GLFW 窗口和交换链
- Bruneton 风格的大气参数化
- 透射率 LUT、单次散射 LUT、近似多次散射 LUT
- Rayleigh 散射、Mie 散射、臭氧吸收项和相函数
- 球体曲率与射线-球相交
- GGX 地表 PBR，陆地粗糙度、海洋 Fresnel 镜面反射
- 两层实时体积云 ray marching，云场噪声预烘焙为 192³ 贴图
- 行星轮廓解析抗锯齿（球面求交 + `fwidth` 覆盖率 + 预乘 alpha）
- 柔和昼夜分割线、地球边缘 limb glow
- 鼠标拖动旋转地球 / `Alt` 拖动旋转相机、滚轮缩放、W/S 调整轨道距离
- Radiance RGBE HDR 六面体读取（上传时打包为 RGB9E5 共享指数格式）

大气和云层不是预渲染视频，也不是一张发光贴图。大气 LUT 在 GPU compute shader 中生成，最终大气、昼夜分割线、limb glow 和云层都在 GPU shader 中计算。

## 构建

需要 Vulkan SDK、CMake 3.24+、支持 C++20 的编译器和 GLFW。若系统没有 GLFW CMake 包，工程会通过 FetchContent 获取 GLFW 3.4。

```powershell
cmake -S . -B build -G Ninja
cmake --build build
build/realtime_earth.exe
```

`glslc` 必须来自 Vulkan SDK，并且位于 `PATH` 或 `VULKAN_SDK/Bin` 中。

## 操作

- 鼠标左键拖动：旋转地球本身
- `Alt` + 左键拖动：旋转观察视角（相机）
- 鼠标滚轮：缩放
- `W` / `S`：沿轨道调整距离
- `Esc`：退出

拖拽方向的符号由实测的屏幕空间行为决定（见 `src/main.cpp` 中 `applyDrag` 的注释）：增大 `earthYaw` 使地表右移，增大 `earthPitch` / `orbitPitch` 使地表上移，增大 `orbitYaw` 使地表左移（因为是相机在绕行）。

可选的自检参数（默认全部关闭，不影响正常运行）：`--cloud-scale`、`--capture` / `--capture-frame`、`--bench`、`--fixed-dt`、`--no-spin`、`--no-clouds`，以及用于方向验证的 `--earth-yaw` / `--earth-pitch` / `--orbit-yaw` / `--orbit-pitch` / `--distance` / `--drag-dx` / `--drag-dy` / `--drag-alt`。

## 资源入口

没有外部资源时，程序会生成稳定的占位地表、法线、粗糙度、云噪声和星空数据，便于先验证 Vulkan 流程。生产数据可以放在下面的路径：

```text
assets/
  stars/px.hdr nx.hdr py.hdr ny.hdr pz.hdr nz.hdr
  earth/albedo.ktx2
  earth/roughness.ktx2
  earth/normal.ktx2
  noise/cloud_base_128.ktx2
  noise/cloud_detail_64.ktx2
```

当前仓库已经实现 Radiance `.hdr` 六面体读取。KTX2/BasisU 地表和云噪声文件仍需要在 `EarthRenderer::createResources` 的上传边界接入对应解码器，着色器描述符布局不需要改变。

## 渲染顺序

1. 初始化 Vulkan、交换链、颜色附件、深度附件和描述符集。
2. 创建 2D/3D LUT storage image，运行 `transmittance.comp`、`scattering.comp`、`multiple_scattering.comp`，并用 pipeline barrier 保证写入可见。
3. 绘制 HDR 星空全屏三角形。
4. 绘制带深度的地球 PBR 球体，使用地表纹理、太阳透射率和视线方向计算地表光照；轮廓处用解析覆盖率做预乘 alpha 混合。
5. 绘制大气球壳，片元着色器沿视线积分大气密度并采样 Rayleigh/Mie LUT；命中行星的射线提前 `discard`，步进采用 16 步 + 抖动。
6. 在半分辨率离屏目标中绘制云层球壳，片元着色器在云体内实时 ray marching（空域探测为空白时直接 `discard`）。
7. 用 `cloud_composite.frag` 把云层缓冲以 Catmull-Rom 上采样合成回主画面。

当前交换链采用常见的 sRGB 颜色附件，片元阶段直接输出线性空间近似值。它还没有独立的 `R16G16B16A16_SFLOAT` HDR 中间目标和最终 tone mapping pass。若用于高动态范围显示或电影级曝光，需要增加 HDR color target、resolve/tonemap pipeline 和相应的颜色管理。

## 物理近似边界

这份代码是可扩展的实时工程骨架，不应被当作已经完成的严格生产级 Bruneton 参考实现。为了控制启动时间、显存和示例代码长度，当前实现有以下明确近似：

- 光谱压缩为 RGB 三通道
- Mie 主能量通过散射 LUT 的 alpha 通道保存
- 3D 散射 LUT 采用简化的高度/角度参数化
- 多次散射目前是一轮 GPU 近似，不是完整多阶迭代
- 无外部地表纹理时使用占位纹理，因此真实地理颜色、粗糙度和法线质量取决于接入的生产资源

若需要和 Bruneton 论文/参考实现逐项对齐，需要继续加入完整的参数化坐标变换、4D scattering texture 或等价分解、多个散射阶次、太阳盘和地面 irradiance LUT，以及 HDR 中间目标和曝光色调映射。当前所有已经存在的最终大气、云层、终止线和 limb glow 仍由 GPU 计算，并未烘焙成视频或单张发光贴图。