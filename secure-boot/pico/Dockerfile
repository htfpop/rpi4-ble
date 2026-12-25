FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates git cmake ninja-build python3 g++ gcc-arm-none-eabi \
    libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib
RUN git clone --depth 1 --branch 2.2.0 https://github.com/raspberrypi/pico-sdk /opt/pico-sdk \
 && git -C /opt/pico-sdk submodule update --init --depth 1 lib/cyw43-driver lib/lwip lib/mbedtls lib/tinyusb
ENV PICO_SDK_PATH=/opt/pico-sdk
# picotool turns the .elf into the .uf2 you drag onto the Pico; build it once here.
RUN apt-get install -y --no-install-recommends pkg-config libusb-1.0-0-dev \
 && git clone --depth 1 --branch 2.2.0 https://github.com/raspberrypi/picotool /tmp/picotool \
 && cmake -S /tmp/picotool -B /tmp/picotool/build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr/local \
 && cmake --build /tmp/picotool/build && cmake --install /tmp/picotool/build && rm -rf /tmp/picotool
