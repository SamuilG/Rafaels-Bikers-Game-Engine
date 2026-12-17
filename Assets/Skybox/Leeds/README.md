# BackToLeeds 天空

两张图均为 Poly Haven 的 8192 × 4096 等距柱状全景图，采用 [CC0 授权](https://polyhaven.com/license)。仅更改了文件名，保留原始 Radiance HDR 数据。纯天空版本可与 Leeds 自带的街区和天际线搭配。

在 **Render Settings → Environment / IBL → Skybox source** 搜索 `Leeds`。下表为面向骑行起点前方（+Z）的建议起点，采用场景曝光 4.5 和 ACES。切换图片后需要手动调整这些参数。

下表中的两张纯天空贴图仅供本地选用，Git 会忽略这两个文件。如需使用，可从下方的原始资源链接下载，并按表中的文件名放到本目录。

| 天气 | 资源 | Total intensity | Background EV | Rotation (deg) |
| --- | --- | ---: | ---: | ---: |
| 阴天 | `Leeds_Overcast_8K.hdr` | 0.25 | −2 | −35° |
| 夜晚 | `Leeds_Night_8K.hdr` | 0.10 | −2 | 0° |

先用 Total intensity 调整街道的环境光与反射，再用 Background EV 单独调整天空的可见亮度。两张图都保留了原拍摄曝光，使用相同的环境光强度时，夜景可能偏亮。

## 原始资源

- 阴天来自 Greg Zaal 的 [Kloofendal Overcast (Pure Sky)](https://polyhaven.com/a/kloofendal_overcast_puresky)。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/kloofendal_overcast_puresky_8k.hdr) 的 MD5 为 `1c2f198f98a83db45b7ff41a031780ed`。
- 夜晚来自 [Kloppenheim 07 (Pure Sky)](https://polyhaven.com/a/kloppenheim_07_puresky)，由 Greg Zaal 拍摄，Jarod Guest 制作纯天空版本。[8K HDR 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/8k/kloppenheim_07_puresky_8k.hdr) 的 MD5 为 `975c3c5f9346078471b8fd88440ff2c0`。
