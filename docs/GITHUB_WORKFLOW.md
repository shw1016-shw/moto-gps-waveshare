# GitHub 账号与 ipa 打包流程

> 建立于 2026-12-01。用于本地代码推送 + GitHub Actions 自动打包未签名 ipa。

## GitHub 账号信息

| 项目 | 值 |
|---|---|
| 注册邮箱 | 693209945@qq.com |
| 用户名 | shw1016-shw |
| 仓库 | https://github.com/shw1016-shw/moto-gps-waveshare |
| 密码 / token | ⚠️ 不记录明文（用户自行保管）。密码泄露会导致仓库被任意改动。 |

## 推送与打包流程

1. 本地提交后推送：
   ```
   cd C:\Users\PRECISION\WorkBuddy\2026-11-03-17-05-25\moto-gps
   git push origin main
   ```
   首次推送时 Windows 凭据管理器会弹浏览器授权，登录 shw1016-shw 即可；之后自动记住。
2. 推送触及 `platforms/ios/**`、`shared/**` 时，自动触发 `.github/workflows/ios-sideload.yml`：
   macOS 云端运行 `scripts/ios/build_sideload_ipa.sh`（xcodegen + xcodebuild，无签名）。
3. 打包结果在 Actions 运行页底部 Artifacts 下载 ipa（约 10~15 分钟）。
4. 下载的 ipa 用爱思助手自签后安装（历史产物参考 `ipa/` 目录）。

## 注意事项

- 本仓库远程是直连 `github.com`（2026-12-01 起改自 ghfast.top 镜像，镜像只读不能推送）。
- 仓库保持 **Public**：macOS runner 仅对私有仓库按 10 倍计费，公开仓库免费。
- token 过期/泄露时在 GitHub → Settings → Developer settings → Tokens 里撤销重建。
