# The sandbox scripts/deploy-tags.sh builds pushed tags in (no network, no host files
# but the source): the same MinGW as the host (Debian 12), so -Werror sees the same warnings.
FROM debian:bookworm-slim
RUN apt-get update \
	&& apt-get install -y --no-install-recommends make g++-mingw-w64-x86-64-posix zip unzip \
	&& rm -rf /var/lib/apt/lists/*
