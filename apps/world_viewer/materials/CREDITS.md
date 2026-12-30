# Genesis 创作工坊材质

工坊场景以本地文件加载下列 [Poly Haven CC0 素材](https://polyhaven.com/license)。作者未参与 Genesis 的开发或认可其工程结论。

| 素材 | 作者 | 用途 |
| --- | --- | --- |
| [Machine Shop 02](https://polyhaven.com/a/machine_shop_02) | Sergej Majboroda | 2K HDR 全景、环境反射 |
| [Wood Table Worn](https://polyhaven.com/a/wood_table_worn) | Dimitrios Savva、Rico Cilliers | 2K JPG，颜色、法线与遮蔽/粗糙度/金属度 |

文件未改动。原始下载地址如下。

- [machine_shop_02_2k.hdr](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/2k/machine_shop_02_2k.hdr)
- [wood_table_worn_diff_2k.jpg](https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/wood_table_worn/wood_table_worn_diff_2k.jpg)
- [wood_table_worn_nor_gl_2k.jpg](https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/wood_table_worn/wood_table_worn_nor_gl_2k.jpg)
- [wood_table_worn_arm_2k.jpg](https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/wood_table_worn/wood_table_worn_arm_2k.jpg)

工坊里的夹具、支柱、紧固件和环境是展示道具。试算只读取当前机构的正式几何、约束与动力条件。

`scenes/*.jpg` 是用本项目原生客户端的 `--studio-shot <场景>.card.clean --shot-size 640 400` 模式渲染的场景入口图。机械燕采用 `bird.up` 的实测最高翼角，草图采用 `sketch.rocker`，其余六幅使用对应场景名。使用上述环境与桌面材质，不包含用户作品、聊天内容或外部截图。预览图不提供试算记录，切换场景后由客户端读取当前版本输入。

## 操作音效

`link_click.wav` 是用 OpenAI Sound 生成的原创金属扣合拟音。剪去前导静音与冗余尾音，合并为单声道，加短淡入淡出并衰减 9 dB。仅在用户接杆、移动关节或调整笔位和旋钮等操作完成时播放，可在「…」关闭。它不表示碰撞、接触或试算通过。

`valve.wav` 是用 OpenAI Sound 生成的原创气阀拟音，取 0.16 秒单次动作，合并为单声道，短淡入淡出并衰减 4 dB。单缸机场景中按 **M** 开关，默认关闭。前台播放经过实际推力由零变为非零的样本或从头进入受推段时触发，暂停和拖动时间轴时静音。声音仅辅助感知节奏，不代表燃烧、真实声压或机械碰撞。

## 珐琅匣示例

`enamel/quill` 与 `enamel/wreath` 由本项目工坊制作。内含本次在独立测试工作台上手动调整的示例配方 `Folio.json` 和由同一配方的实测笔迹生成的 `Enamel.png`。「翠羽」取翼尖相对连杆的运动，「金环」取两枚齿轮分别提供的横纵坐标。两者均不携带个人相册编号、工程 BOM 或外部美术素材。
