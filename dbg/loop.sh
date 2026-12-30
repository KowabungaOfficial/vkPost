#!/bin/bash
# loop.sh <runs> <library or empty> <what>
export MESA_SHADER_CACHE_DISABLE=1 VKPOST_CONFIG_FILE=/dev/null VKPOST_CRASH_GUARD=0 DISPLAY=:80 SDL_VIDEODRIVER=x11 VKPOST_CONFIG="effects=cas:smaa:taa:deband:grain"
export DEBUGINFOD_URLS="https://debuginfod.ubuntu.com"
k=0; h=0; l=""; shown=0
for i in $(seq $1); do ms=$((180 + RANDOM % 160))
  LD_PRELOAD="/tmp/stopper.so $2" build/tests/vkpost-gl-sdl-test --frames 100000 --wait-ms 1 --exit $ms >/tmp/x.log 2>&1 & p=$!
  s=""; for t in $(seq 200); do sleep 0.05; read -r _ _ s _ </proc/$p/stat 2>/dev/null || { s=gone; break; }; [ "$s" = T ] && break; [ "$s" = Z ] && break; done
  if [ "$s" = T ]; then k=$((k + 1)); l+="$ms "
    if [ $shown -lt ${SHOW:-3} ]; then shown=$((shown + 1)); echo "#### $3, exit at $ms"
      sudo -E gdb -batch -iex "set debuginfod enabled on" -p $p -ex "thread apply all -s bt 45" 2>/dev/null | grep -E "^#|^Thread" | grep -v "futex\|pthread_cond\|cnd_wait\|clone3\|start_thread\|impl_thrd" | cut -c1-250 | head -150; fi
    kill -KILL $p
  elif [ "$s" != Z ] && [ "$s" != gone ]; then h=$((h + 1)); kill -KILL $p; fi
  wait $p 2>/dev/null; done 2>/dev/null
echo "$3: $k of $1 crashed, $h hung: $l"
