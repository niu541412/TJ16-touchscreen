CC ?= clang
CFLAGS ?= -Wall -Wextra -O2 -mmacosx-version-min=10.13
ARCHFLAGS ?=
FRAMEWORKS = -framework IOKit -framework CoreFoundation -framework CoreGraphics -framework ApplicationServices
APP_NAME = TJTouch
APP_BUNDLE = .build/$(APP_NAME).app
APP_CONTENTS = $(APP_BUNDLE)/Contents
APP_MACOS = $(APP_CONTENTS)/MacOS
APP_RESOURCES = $(APP_CONTENTS)/Resources

.PHONY: all clean

all: .build/tjtouch
app: $(APP_CONTENTS)/.built

.build:
	mkdir -p .build

.build/tjtouch: src/tjtouch.c | .build
	$(CC) $(ARCHFLAGS) $(CFLAGS) $< -o $@ $(FRAMEWORKS)

$(APP_CONTENTS)/.built: .build/tjtouch src/TJTouchMenu.m packaging/TJTouch-Info.plist | .build
	mkdir -p "$(APP_MACOS)" "$(APP_RESOURCES)"
	$(CC) $(ARCHFLAGS) -Wall -Wextra -O2 -fobjc-arc -mmacosx-version-min=10.13 src/TJTouchMenu.m -o "$(APP_MACOS)/$(APP_NAME)" -framework Cocoa -framework CoreGraphics
	cp .build/tjtouch "$(APP_RESOURCES)/tjtouch-helper"
	chmod +x "$(APP_RESOURCES)/tjtouch-helper"
	cp packaging/assets/TJTouchIcon.icns "$(APP_RESOURCES)/TJTouchIcon.icns"
	cp packaging/assets/StatusIconTemplate.png "$(APP_RESOURCES)/StatusIconTemplate.png"
	cp packaging/assets/StatusIconTemplate@2x.png "$(APP_RESOURCES)/StatusIconTemplate@2x.png"
	cp packaging/TJTouch-Info.plist "$(APP_CONTENTS)/Info.plist"
	touch "$@"

clean:
	rm -rf .build
