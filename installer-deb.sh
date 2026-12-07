#!/bin/sh

yellow=`echo "\033[01;33m"`
green=`echo "\033[01;32m"`
red=`echo "\033[01;31m"`
white=`echo "\033[m"`

KLIPPER_PATH="${HOME}/klipper"
KLIPPY_EXTRA_DIR=$KLIPPER_PATH/klippy/extras
GCODE_SHELL_CMD=$KLIPPY_EXTRA_DIR/gcode_shell_command.py
SHAPER_CONFIG=$KLIPPY_EXTRA_DIR/calibrate_shaper_config.py
CONFIG_FILE="${HOME}/printer_data/config/printer.cfg"
PRINTER_DATA_DIR="${HOME}/printer_data"
GUPPY_DIR="${HOME}/guppyscreen"

has_moonraker() {
    echo "Checking for a working Moonraker"
    MRK_KPY_OK=`curl -s localhost:7125/server/info | jq .result.klippy_connected`
    if [ "$MRK_KPY_OK" != "true" ]; then
	printf "${yellow}Moonraker is not properly setup at port 7125. Please fix moonraker ${white}\n"
    fi
}

get_klipper_paths() {
    KLIPPER_PATH=`curl -s localhost:7125/printer/info | jq -r .result.klipper_path`
    if [ -z "$KLIPPER_PATH" -o "$KLIPPER_PATH" = "null" ]; then
	# jq answers with the literal string "null" for a JSON null, and with
	# nothing at all when curl is refused and jq gets empty input. Leaving
	# either in place builds every path below from it, so
	# install_guppy_goodies would copy into null/klipper/extras. Assign
	# the default before printing, the way installer.sh does.
	KLIPPER_PATH="${HOME}/klipper"
	printf "${green} Falling back to klipper path: $KLIPPER_PATH ${white}\n"
    fi

    printf "${green} Found klipper path: $KLIPPER_PATH ${white}\n"

    KLIPPY_EXTRA_DIR=$KLIPPER_PATH/klippy/extras
    GCODE_SHELL_CMD=$KLIPPY_EXTRA_DIR/gcode_shell_command.py
    SHAPER_CONFIG=$KLIPPY_EXTRA_DIR/calibrate_shaper_config.py


    CONFIG_FILE=`curl -s localhost:7125/printer/info | jq -r .result.config_file`
    if [ -z "$CONFIG_FILE" -o "$CONFIG_FILE" = "null" ]; then
	# Same empty-or-"null" trap as the klipper path. CONFIG_DIR is derived from
	# CONFIG_FILE below by dirname, so the default has to be file-shaped:
	# a bare directory would put CONFIG_DIR one level too high and every
	# path install_guppy_goodies derives from it with it.
	CONFIG_FILE="${HOME}/printer_data/config/printer.cfg"
    fi

    CONFIG_DIR=$(dirname "$CONFIG_FILE")
    if [ "$CONFIG_FILE" = "${HOME}/printer_data/config/printer.cfg" ]; then
	printf "${green} Falling back to config dir: $CONFIG_DIR ${white}\n"
    fi
    PRINTER_DATA_DIR=$(dirname "$CONFIG_DIR")    
    printf "${green} Found config dir: $CONFIG_DIR ${white}\n"
    printf "${green} Found printer_data dir: $PRINTER_DATA_DIR ${white}\n"
    
}

install_services() {
    sed -i "s|<USER>|$USER|g" ${HOME}/guppyscreen/debian/guppyscreen.service
    # This one carried a hardcoded /home/biqu, the BTT Pad's default user, so
    # the unit pointed at nothing on any machine with a different account.
    sed -i "s|<USER>|$USER|g" ${HOME}/guppyscreen/debian/disable_blinking_cursor.service

    sudo cp ${HOME}/guppyscreen/debian/disable_blinking_cursor.service /etc/systemd/system
    sudo cp ${HOME}/guppyscreen/debian/guppyscreen.service /etc/systemd/system
    sudo systemctl enable disable_blinking_cursor.service
    sudo systemctl enable guppyscreen.service    
    printf "${green}Configuring guppyscreen services ${white}\n"

    sudo systemctl disable KlipperScreen.service

    # allow users in netdev group to modify wifi
    if grep -q "GROUP=netdev" /lib/systemd/system/wpa_supplicant.service ; then
	printf "${green}WPA Supplicant already grants access to GROUP netdev ${white}\n"
    else
	sudo sed -i 's/\/run\/wpa_supplicant/"DIR=\/run\/wpa_supplicant GROUP=netdev"/g' /lib/systemd/system/wpa_supplicant.service
    fi
}

install_guppy_goodies() {
    printf "${green}Setting up Guppy Macros ${white}\n"
    if [ ! -f $GCODE_SHELL_CMD ]; then
	printf "${green}Installing gcode_shell_command.py for klippy ${white}\n"
	cp $GUPPY_DIR/k1_mods/gcode_shell_command.py $GCODE_SHELL_CMD
    fi

    cp $GUPPY_DIR/k1_mods/calibrate_shaper_config.py $SHAPER_CONFIG

    mkdir -p $CONFIG_DIR/GuppyScreen/scripts
    sed -i "s|<CONFIG_DIR>|$CONFIG_DIR|g; s|<KLIPPER_PATH>|$KLIPPER_PATH|g" $GUPPY_DIR/debian/guppy_cmd.cfg
    cp $GUPPY_DIR/debian/*.cfg $CONFIG_DIR/GuppyScreen
    cp $GUPPY_DIR/scripts/*.py $CONFIG_DIR/GuppyScreen/scripts

    # See installer.sh: cp preserves an existing destination's mode, and these
    # two are execed by gcode_shell_command rather than imported.
    chmod a+x $CONFIG_DIR/GuppyScreen/scripts/calibrate_shaper.py \
             $CONFIG_DIR/GuppyScreen/scripts/graph_belts.py
    
    if grep -q "include GuppyScreen" $CONFIG_DIR/printer.cfg ; then
	echo "printer.cfg already includes GuppyScreen cfgs"
    else
	printf "${green}Including guppyscreen cfgs in printer.cfg ${white}\n"
	sed -i '1s;^;\[include GuppyScreen/*\.cfg\]\n;' $CONFIG_DIR/printer.cfg
    fi

    sed -i "s|<GUPPY_DIR>|$GUPPY_DIR|g; s|<PRINTER_DATA_DIR>|$PRINTER_DATA_DIR|g" $GUPPY_DIR/debian/guppyconfig.json
    
    cp $GUPPY_DIR/debian/guppyconfig.json $GUPPY_DIR
    mkdir $GUPPY_DIR/thumbnails
}

restart_services() {
    printf "${green}Restarting Guppy Screen services ${white}\n"
    sudo service disable_blinking_cursor restart
    service guppyscreen restart
}


ARCH=`uname -m`
echo "Found arch $ARCH"

if [ "$ARCH" = "aarch64" ]; then
    printf "${green}Installing Guppy Screen ${white}\n"

    ASSET_URL="https://github.com/JuggyMcNutty/vibescreen/releases/latest/download/guppyscreen-arm.tar.gz"
    
    curl -s -L $ASSET_URL -o /tmp/guppyscreen.tar.gz
    tar xf /tmp/guppyscreen.tar.gz -C ${HOME}

    has_moonraker
    get_klipper_paths
    install_services
    install_guppy_goodies
    restart_services

    printf "${green}Successfully installed Guppy Screen ${white}\n"
else
    printf "${red}Terminating... Your OS Platform has not been tested with Guppy Screen ${white}\n"
    exit 1
fi
