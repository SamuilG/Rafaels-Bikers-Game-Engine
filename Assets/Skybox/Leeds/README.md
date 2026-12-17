# BackToLeeds 天空

这里的资源均为 Poly Haven 的 8192 × 4096 等距柱状全景图，采用 [CC0 授权](https://polyhaven.com/license)。仅更改了文件名，保留原始 Radiance HDR 数据。

在 **Render Settings → Environment / IBL → Skybox source** 搜索 `Leeds`。切换图片后手动调整下列参数，待 **Active sky** 显示新图后再保存场景。可在编辑视口打开 **Show Viewport Skybox**。

## 雨前街区和城市夜景

以下设置在骑行起点附近朝 +Z 的局部街区试拍过。使用场景曝光 4.5、ACES、DDGI，主方向光强度为 0。保留贴图里的天际线和灯光有助于丰富路面反射。照片中的建筑随天空旋转，没有场景几何体的视差，建议从街面检查屋顶和路口的衔接。

| 参数 | 雨前低云 | 蓝调城市夜景 |
| --- | --- | --- |
| Skybox source | [Leeds_StormFront_8K.hdr](Leeds_StormFront_8K.hdr) | [Leeds_CityLights_8K.hdr](Leeds_CityLights_8K.hdr) |
| Total intensity | 0.46 | 0.18 |
| Background EV | −4.00 | −1.50 |
| Rotation (deg) | −135° | +14° |
| Environment tint (RGB) | 0.83, 0.92, 1.00 | 0.72, 0.88, 1.00 |
| Saturation | 1.00 | 0.80 |

- 雨前低云朝向街道尽头。将旋转改为 −25°、背景曝光改为 −4.25 EV，可让亮云从屋顶上方露出。
- 城市夜景中，远处的尖顶来自全景图。将旋转改为 +98°、背景曝光改为 −2.25 EV，可换成远处的城市灯光与较亮的蓝色天际线。

## 无建筑的纯天空

高机位或开阔区域可以选用以下两张。将 Environment tint 恢复为白色，Saturation 恢复为 1。

下表中的两张纯天空贴图仅供本地选用，Git 会忽略这两个文件。如需使用，可从下方的原始资源链接下载，并按表中的文件名放到本目录。

| 天气 | 资源 | Total intensity | Background EV | Rotation (deg) |
| --- | --- | ---: | ---: | ---: |
| 阴天 | `Leeds_Overcast_8K.hdr` | 0.25 | −2 | −35° |
| 夜晚 | `Leeds_Night_8K.hdr` | 0.10 | −2 | 0° |

先用 Total intensity 调整街道的环境光与反射，再用 Background EV 单独调整天空的可见亮度。

## 原始资源

- 雨前低云来自 Greg Zaal 的 [Cedar Bridge](https://polyhaven.com/a/cedar_bridge)。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/cedar_bridge_8k.hdr) 的 MD5 为 `53422c9545fa3ee4496668d892d13550`。
- 蓝调城市夜景来自 Greg Zaal 的 [Golden Bay](https://polyhaven.com/a/golden_bay)。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/golden_bay_8k.hdr) 的 MD5 为 `3eb923630611f12d0dfd77eb02f37a75`。
- 阴天来自 Greg Zaal 的 [Kloofendal Overcast (Pure Sky)](https://polyhaven.com/a/kloofendal_overcast_puresky)。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/kloofendal_overcast_puresky_8k.hdr) 的 MD5 为 `1c2f198f98a83db45b7ff41a031780ed`。
- 夜晚来自 [Kloppenheim 07 (Pure Sky)](https://polyhaven.com/a/kloppenheim_07_puresky)，由 Greg Zaal 拍摄，Jarod Guest 制作纯天空版本。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/kloppenheim_07_puresky_8k.hdr) 的 MD5 为 `975c3c5f9346078471b8fd88440ff2c0`。
