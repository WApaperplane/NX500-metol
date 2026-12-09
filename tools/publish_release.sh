#!/usr/bin/env bash
# publish_release.sh -- 把 dist/ 里的四个包 + 说明推到 GitHub Release。
#
# 用法（token 只走环境变量，不落盘）：
#   GH_TOKEN=<fine-grained PAT, 需 Contents: write> bash tools/publish_release.sh [TAG]
#
# 做的事：
#   1) 校验四个 zip 与其 .md5 都在
#   2) 若 tag 不存在，用 API 建 release（正文取 dist/RELEASE_NOTES_<ver>.md）
#   3) 逐个上传 asset（curl --data-binary，幂等：已存在同名 asset 时先删后传）
#   4) 打印 release URL 与 asset 清单
set -euo pipefail
cd "$(dirname "$0")/.."

VER=$(sed -n 's/^version[[:space:]]\+\([0-9.]\+\)[[:space:]].*/\1/p' VERSION | head -1)
TAG=${1:-v$VER}
# 仓库已从 metol 改名为 NX500-metol（旧路径 301）；API 不跟随 301，必须写新名
REPO=${GH_REPO:-WApaperplane/NX500-metol}
TOKEN=${GH_TOKEN:-${GITHUB_TOKEN:-}}
API=https://api.github.com

[ -n "$TOKEN" ] || { echo '!! 缺 GH_TOKEN（Contents: write 的 PAT）' >&2; exit 2; }

ASSETS=(
  "dist/Metol-$VER.zip"
  "dist/Metol-$VER.zip.md5"
  "dist/Metol-$VER-EN.zip"
  "dist/Metol-$VER-EN.zip.md5"
  "dist/Metol-$VER-reframe.zip"
  "dist/Metol-$VER-reframe.zip.md5"
  "dist/Metol-$VER-reframe-EN.zip"
  "dist/Metol-$VER-reframe-EN.zip.md5"
)
NOTES="dist/RELEASE_NOTES_$VER.md"

for f in "${ASSETS[@]}" "$NOTES"; do
  [ -f "$f" ] || { echo "!! 缺 $f" >&2; exit 1; }
done

# Windows 的 schannel 后端会把"吊销检查服务器离线"当硬错误，GitHub API 直接失败；
# 显式关掉吊销检查（仅 schannel 认识这个开关，Linux 上不能带）。
CURL_SSL=()
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) CURL_SSL=(--ssl-no-revoke);; esac

api() { curl -sS "${CURL_SSL[@]+"${CURL_SSL[@]}"}" -H "Authorization: Bearer $TOKEN" -H 'Accept: application/vnd.github+json' \
               -H 'X-GitHub-Api-Version: 2022-11-28' "$@"; }

# ---- 0) 先推分支与 tag（release 的 tag 必须指向已上线的提交）----
if [ "${NO_PUSH:-0}" != "1" ]; then
  AUTH=$(printf 'x-access-token:%s' "$TOKEN" | base64 | tr -d '\n')
  BRANCH=$(git rev-parse --abbrev-ref HEAD)
  echo "push $BRANCH → $REPO"
  git -c http.extraheader="Authorization: Basic $AUTH" \
      push "https://github.com/$REPO.git" "$BRANCH:$BRANCH"
  git tag -f "$TAG" >/dev/null
  git -c http.extraheader="Authorization: Basic $AUTH" \
      push "https://github.com/$REPO.git" "refs/tags/$TAG"
else
  echo '跳过推送（NO_PUSH=1）'
fi

# ---- 1) release 存在吗 ----
rel=$(api "$API/repos/$REPO/releases/tags/$TAG" || true)
if printf '%s' "$rel" | grep -q '"id"'; then
  rid=$(printf '%s' "$rel" | python -c "import json,sys;print(json.load(sys.stdin)['id'])")
  echo "release $TAG 已存在（id=$rid），只补 asset"
else
  payload=$(python - "$TAG" "$VER" "$NOTES" <<'PY'
import json,sys
tag,ver,notes=sys.argv[1],sys.argv[2],sys.argv[3]
print(json.dumps({"tag_name":tag,"name":"Metol "+ver,
                  "body":open(notes,encoding="utf-8").read(),
                  "draft":False,"prerelease":False}))
PY
)
  resp=$(api -X POST "$API/repos/$REPO/releases" -d "$payload")
  rid=$(printf '%s' "$resp" | python -c "import json,sys;d=sys.stdin.read();print(json.loads(d).get('id','') if d.strip() else '')")
  if [ -z "$rid" ]; then
    # Windows schannel / 仓库改名时 POST 回来可能是空体或 301，按 tag 再查一次
    rid=$(api "$API/repos/$REPO/releases/tags/$TAG" | python -c "import json,sys;d=sys.stdin.read();print(json.loads(d).get('id','') if d.strip() else '')")
  fi
  [ -n "$rid" ] || { echo "!! 建 release 失败：$resp" >&2; exit 1; }
  echo "release $TAG 已创建（id=$rid）"
fi

# ---- 2) 上传 asset（同名先删，保证可重跑）----
for f in "${ASSETS[@]}"; do
  name=$(basename "$f")
  old=$(api "$API/repos/$REPO/releases/$rid/assets" | python - "$name" <<'PY'
import json,sys
name=sys.argv[1]
for a in json.load(sys.stdin):
    if a["name"]==name: print(a["id"]); break
PY
)
  [ -z "$old" ] || api -X DELETE "$API/repos/$REPO/releases/assets/$old" >/dev/null
  up=$(curl -sS "${CURL_SSL[@]+"${CURL_SSL[@]}"}" -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/octet-stream' \
        --data-binary "@$f" \
        "https://uploads.github.com/repos/$REPO/releases/$rid/assets?name=$name")
  printf '%s' "$up" | grep -q '"state"' && echo "  ✓ $name" || { echo "  !! $name 上传失败：$up" >&2; exit 1; }
done

echo
echo "release: https://github.com/$REPO/releases/tag/$TAG"
