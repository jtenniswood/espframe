#!/usr/bin/env bash
# Run one native CI build with a workspace owned by the Docker daemon.
set -euo pipefail

inputs=()
outputs=()
while (($#)); do
  case "$1" in
    --input) inputs+=("$2"); shift 2 ;;
    --output) outputs+=("$2"); shift 2 ;;
    --) shift; break ;;
    *) echo "Unexpected native build option: $1" >&2; exit 2 ;;
  esac
done
if (($# == 0)); then
  echo "A native build command is required" >&2
  exit 2
fi

container=$(docker create --volume /workspace --workdir /workspace espressif/idf:v6.1.1 "$@")
trap 'docker rm -fv "$container" >/dev/null' EXIT

# The runner's checkout path belongs to the runner container. The Docker
# daemon cannot bind mount that path reliably from its host filesystem.
git archive HEAD | docker cp - "$container:/workspace"
if ((${#inputs[@]})); then
  tar --format=ustar --no-xattrs -cf - -- "${inputs[@]}" | docker cp - "$container:/workspace"
fi

docker start -a "$container"
if ((${#outputs[@]})); then
  for output in "${outputs[@]}"; do
    output_dir=$(dirname "$output")
    mkdir -p "$output_dir"
    docker cp "$container:/workspace/$output" "$output_dir/"
  done
fi
