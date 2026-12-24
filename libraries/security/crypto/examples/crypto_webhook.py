"""Runs crypto_webhook (the command given) with the secret that GitHub's documentation gives
for a test of such a program."""
import os
import subprocess
import sys

secret = {'WEBHOOK_SECRET': "It's a Secret to Everybody"}
# From WSL, a Windows program gets only the variables that WSLENV names.
names = {'WSLENV': ':'.join(filter(None, [os.environ.get('WSLENV'), *secret]))}
sys.exit(subprocess.run(sys.argv[1:], env=os.environ | secret | names).returncode)
