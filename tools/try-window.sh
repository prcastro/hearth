D=/tmp/opencode/hearth-lead/live; B=/home/ubuntu/dev/hearth-wt/try/bin; cd $D; U=ws://127.0.0.1:18080/gateway
$B/hearthd --listen 127.0.0.1:18080 --data-dir $D/data --media-port 18443 > srv3.log 2>&1 & SP=$!
export DISPLAY=:392; Xvfb :392 -screen 0 1100x720x24 >/dev/null 2>&1 & XP=$!
sleep 1.5; $B/hearth $U > gui.log 2>&1 & GP=$!
sleep 2
xdotool mousemove 610 326 click 1; sleep .3; xdotool type --delay 40 ann; xdotool key Tab; sleep .2; xdotool type --delay 40 password-ann-1; sleep .3; xdotool key Return; sleep 2; import -window root g2.png
CHID=263090667805212672
xdotool mousemove 150 137 click 1; sleep 1; import -window root g3.png
timeout 10 $B/hearth-cli $U --state $D/b.json send $CHID "Are you in the **window** now?" >/dev/null; sleep .7; import -window root g1.png
xdotool mousemove 600 690 click 1; sleep .2; xdotool type --delay 30 "Yes! Typed in the real app."; sleep .2; xdotool key Return; sleep 1; import -window root g4.png; sleep 3; import -window root g5.png
timeout 10 $B/hearth-cli $U --state $D/b.json read $CHID | tail -2 | grep -o '"body":"[^"]*"'
grep VmRSS /proc/$GP/status /proc/$SP/status; cat gui.log | head -5
kill $GP; sleep .3; kill $SP $XP; sleep .3
unset DISPLAY; montage g2.png g3.png g1.png g4.png -tile 2x2 -geometry 950x+8+8 gui3.png
