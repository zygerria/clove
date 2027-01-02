CFLAGS = -std=c99 -D_POSIX_C_SOURCE=200809L -Os -Wall -Wextra -pedantic \
	-fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3
LDFLAGS = -Wl,-z,relro,-z,now
PQ = $(HOME)/.cache/clove-build/target/release/libomemo_pq_go.a
LDLIBS = -lssl -lcrypto -lexpat -lresolv -lm
SOUND = -lpulse-simple -lpulse -lopus -lpthread
CLASSIC = classic0.o classic2.o picomemo/omemo0.o picomemo/omemo2.o \
	picomemo/hacl.o picomemo/openssl.o
OBJ = main.o screen.o picture.o call.o jingle.o rtc.o jitter.o srtp.o stun.o share.o sound.o voice.o file.o photo.o text.o omemo.o xmpp.o store.o net.o $(CLASSIC)
HDR = screen.h picture.h call.h jingle.h rtc.h jitter.h srtp.h stun.h share.h sound.h voice.h file.h photo.h text.h omemo.h classic.h xmpp.h store.h net.h config.h

clove: $(OBJ) $(PQ)
	$(CC) $(LDFLAGS) -Wl,--gc-sections -o $@ $(OBJ) $(PQ) $(LDLIBS) $(SOUND)

clove-screen: ../screen/Cargo.toml ../screen/Cargo.lock ../screen/src/*.rs
	cd ../screen && cargo build --release --locked --target-dir target
	cp ../screen/target/release/clove-screen $@

$(OBJ): $(HDR)

call.o jitter.o share.o voice.o: %.o: %.c
	$(CC) $(CFLAGS) $(shell pkg-config --cflags opus) -c -o $@ $<

classic0.o classic2.o: classic.c
	$(CC) $(CFLAGS) -DVERSION=$(@:classic%.o=%) -c -o $@ classic.c

picomemo/omemo0.o picomemo/omemo2.o picomemo/hacl.o picomemo/openssl.o:
	$(CC) -O2 -w -Ipicomemo -c -o $@ $(@:.o=.c)

clean:
	rm -f clove clove-screen *.o picomemo/*.o

.PHONY: clean
