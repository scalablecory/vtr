"""Runs crypto_webhook (the command given) with the secret that GitHub's documentation gives
for a test of such a program."""
import os
import subprocess
import sys

sys.exit(subprocess.run(sys.argv[1:],
                        env=os.environ | {'WEBHOOK_SECRET': "It's a Secret to Everybody"}).returncode)
