# Read-only: CPU use per thread of the MPC app over SECS seconds, in % of one core. Writes nothing.
SECS=${1:-5}
P=$(pidof MPC | awk '{print $1}')
snap() { for t in /proc/$P/task/*; do s=$(sed 's/.*) //' $t/stat 2>/dev/null | awk '{print $12+$13}'); echo "$1 ${t##*/} $s $(cat $t/comm 2>/dev/null)"; done; }
A=$(snap a); sleep $SECS; B=$(snap b)
printf '%s\n%s\n' "$A" "$B" | awk -v secs=$SECS '$1=="a" { a[$2]=$3; next } { d=$3-a[$2]; if (d>0) { n=$4; for(i=5;i<=NF;i++) n=n" "$i; printf "%6.1f%%  %s\n", d/secs, n; tot+=d } } END { printf "%6.1f%%  TOTAL\n", tot/secs }' | sort -rn | head -n 12
