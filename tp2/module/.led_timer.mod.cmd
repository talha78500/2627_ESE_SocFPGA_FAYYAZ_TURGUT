savedcmd_led_timer.mod := printf '%s\n'   led_timer.o | awk '!x[$$0]++ { print("./"$$0) }' > led_timer.mod
