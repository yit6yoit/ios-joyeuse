#!/bin/bash
# Wait for one GitHub build and download what it made.   ci-wait.sh RUN_ID OUTDIR [ARTIFACT_PREFIX]
# The first machine to succeed delivers; ends when that happens or when all have failed.
R=yit6yoit/ios-joyeuse; id=$1; out=$2; prefix=${3:-}; declare -A seen
mkdir -p "$out"
for ((i = 0; i < 480; i++)); do
	open=0
	while IFS=$'\t' read -r jid name st co; do
		[[ -n $jid ]] || { open=1; continue; }
		[[ $st == completed ]] || { open=1; continue; }
		[[ -z ${seen[$jid]} ]] || continue
		seen[$jid]=1; echo "$(date +%H:%M) $name: $co"
		if [[ $co == success ]]; then
			m=${name##*\(}; m=${m%\)}; a=$prefix; [[ $name != *\(* ]] || a=$prefix${prefix:+-}$m
			gh run download "$id" -R $R ${a:+-n "$a"} -D "$out" && find "$out" -type f | head -20 && exit 0
			echo "download failed"; unset "seen[$jid]"; open=1
		elif [[ $co == failure ]]; then
			gh api --allow-escape-sequences "repos/$R/actions/jobs/$jid/logs" 2>/dev/null | sed 's/^20[0-9-]*T[0-9:.]*Z //; s/\x1b\[[0-9;]*m//g' >"$out/failed-$jid.log"
			grep -aE '^[^ ]+: error: |^/[^ ]*:[0-9]+:[0-9]+: (fatal )?error:|not applied|Undefined symbols|\*\*\* \[' "$out/failed-$jid.log" | cut -c1-260 | sort -u | head -30
		fi
	done < <(gh api "repos/$R/actions/runs/$id/jobs" -q '.jobs[]|[.id,.name,.status,.conclusion]|@tsv' 2>/dev/null)
	((open)) || [[ ${#seen[@]} == 0 ]] || { echo "no machine succeeded"; exit 1; }
	sleep 12
done
echo "gave up after 100 minutes"; exit 1
