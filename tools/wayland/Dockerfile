FROM ubuntu:26.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    dbus dbus-user-session ffmpeg fonts-dejavu-core grim imagemagick libasound2t64 libfontconfig1 libharfbuzz0b \
    libsdl2-2.0-0 libvulkan1 libxcb-randr0 libxkbcommon0 mesa-vulkan-drivers mpv pipewire procps libfreetype6 libwayland-client0 python3 sway swaybg \
    wireplumber xdg-desktop-portal xdg-desktop-portal-wlr \
    && rm -rf /var/lib/apt/lists/*
