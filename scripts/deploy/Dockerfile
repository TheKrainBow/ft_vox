# The sandbox scripts/deploy-tags.sh builds pushed tags in (no network, no host files
# but the source), and the one the production server runs in (scripts/systemd/
# ft_vox-server.service). Same Debian as the host, so -Werror sees the same warnings and
# a host-built ft_vox_server (make prod-server) runs here too.
FROM debian:bookworm-slim
RUN apt-get update \
	&& apt-get install -y --no-install-recommends make g++ pkg-config libglew-dev g++-mingw-w64-x86-64-posix zip unzip \
	&& rm -rf /var/lib/apt/lists/*
