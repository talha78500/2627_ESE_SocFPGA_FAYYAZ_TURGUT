savedcmd_led_proc.mod := printf '%s\n'   led_proc.o | awk '!x[$$0]++ { print("./"$$0) }' > led_proc.mod
