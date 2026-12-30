#!/usr/bin/env bash
# Reuse the Release assets, but keep all saves in the build tree.
set -eo pipefail
cd "$(dirname "$0")/.."
root=$PWD
build=$root/build/linux-x86_64/Release
cmake --build "$build" --target lc1-server lc1-client
cd "$build"
source generators/conanrun.sh
mkdir -p population-preview/runtime/server/saves
cd population-preview
ln -sfn "$build/shaders" shaders
ln -sfn "$root/runtime/client" runtime/client
for file in "$root"/runtime/server/*; do
    case "${file##*/}" in saves|config.yaml) continue ;; esac
    ln -sfn "$file" runtime/server/
done
sed 's/^default_save:.*/default_save: "100k"/' "$root/runtime/server/config.yaml" >runtime/server/config.yaml
if [[ ! -d runtime/server/saves/100k ]]; then
    cp -R "$root/runtime/server/saves/01" runtime/server/saves/100k
    touch runtime/server/saves/100k/population-demo
fi
exec python3 "$root/tools/run-cs.py" "${ADDR:-127.0.0.1:24680}" "$build/lc1-server" "$build/lc1-client" -- "$@"
