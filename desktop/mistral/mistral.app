# Mistral (maintainer, 2026-11-15): Voidix's own web browser. Not one of the trusted apps: it runs in Voidix's app sandbox (its
# home is ~/.apps/mistral, the internet is asked for once), and WebKit puts every web page process in a sandbox of its own
# inside that (maintainer, 2026-11-20: both sandboxes, as for LibreWolf; /etc/voidix/mistral-no-sandbox switches WebKit's off).
# It draws its own top row (the tabs and the window buttons).
name     = Mistral
command  = /usr/bin/mistral
icon     = vk:browser
windows  = one
titlebar = app
