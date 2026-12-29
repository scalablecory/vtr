#!/bin/sh
# Gives the server its own copy of a new certificate, and starts it again. certbot runs this after
# each renewal. The first time, for the certificate that is there already, you do:
#   sudo RENEWED_LINEAGE=/etc/letsencrypt/live/lamp.example.org \
#        /etc/letsencrypt/renewal-hooks/deploy/lamp
set -e
name=lamp.example.org # the certificate's
user=lamp             # whom the server runs as
folder=/etc/lamp      # for the copies
service=lamp          # what systemd calls the server

[ "${RENEWED_LINEAGE##*/}" = "$name" ] || exit 0 # another certificate of this machine
install -d -m 700 -o "$user" "$folder"
install -m 600 -o "$user" "$RENEWED_LINEAGE/fullchain.pem" "$RENEWED_LINEAGE/privkey.pem" "$folder"
systemctl restart "$service"
