# 分支与推送规范：远端只有 main 和 dev，任何推送均需当次明确同意

<!-- status: superseded（「免确认自动推 dev」的常设授权已废止；仅保留「远端只有 main / dev、只在本地 dev 提交」的分支约定） -->

远端 `origin`（`https://github.com/G1oow/Netmusic.git`）只允许存在 `main` 与 `dev` 两条分支。本地修改与提交只在 `dev` 分支进行，不建其它分支，`main` 不做直接修改。

**任何分支（含 `dev`）的 `git push`、任何 PR / MR，以及任何远端 Issue 的创建、提交、修改、关闭或评论，都必须先取得用户当次的明确同意**；此类授权仅限当次有效，绝不跨任务继承。推送 `main`、force push、删除分支或标签同样需要当次明确确认。原先「项目前期 Agent 可不经逐次同意自动推送到 `dev`」的常设授权已废止，不得再作为执行依据。

## 后果

- 代码改动就绪后只在本地 `dev` 分支按 Conventional Commits 提交，并在汇报里说明改了什么；是否推送、何时推送由用户当次决定。
- 提交前仍须检查 `git status`，保证 `.toolchain/`、`.runtime/`、`dist/`、`build/` 按 `.gitignore` 不入库。
- 本地 `dev` 领先 `origin/dev` 是正常状态；首次推送或任何远端操作前先向用户确认。
