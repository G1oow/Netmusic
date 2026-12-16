# 分支与推送规范：远端只有 main 和 dev，前期允许 Agent 自动推 dev

<!-- status: accepted -->

远端 `origin`（`https://github.com/G1oow/Netmusic.git`）只允许存在 `main` 与 `dev` 两条分支。项目前期（用户口头宣布"前期"结束之前），Agent 在 `dev` 分支完成本地提交后**可不经逐次同意自动推送到 `dev`**，但每次推送仍要在汇报里说明推送了什么。`main` 不在该授权范围内：推送 `main` 或任何改写历史的操作（force push、删分支、改标签）仍需用户当次明确同意。其他分支一律不建、不推。

## 后果

- 当前远端为空仓库、本地 `main` 无提交；首个提交落在本地 `dev`，`main` 与远端 `main` 的建立留待用户决定（推送 `main` 需单独确认）。
- 授权是"当前会话给出的、项目前期有效"的常设许可，优先级高于全局默认的"推流需当次同意"；一旦用户宣布前期结束，即恢复逐次确认。
- 提交前仍须检查 `git status` 并保证 `.toolchain/`、`.runtime/`、`dist/` 等按 `.gitignore` 不入库。
