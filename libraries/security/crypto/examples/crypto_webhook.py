"""Runs crypto_webhook (the command given) with the secret that GitHub's documentation gives
for a test of such a program."""
import os
import subprocess
import sys

secret = {'WEBHOOK_SECRET': "It's a Secret to Everybody"}
sys.exit(subprocess.run(sys.argv[1:], env=os.environ | secret).returncode)
