ssi: ssi.c
	gcc ssi.c -lreadline -lhistory -o ssi
clean:
	rm -f ssi