import serial,sys,time
import glob; port=sorted(glob.glob('/dev/ttyACM*'))[0]; out=sys.argv[1]; dur=float(sys.argv[2]); init=sys.argv[3] if len(sys.argv)>3 else None
s=serial.Serial(); s.port=port; s.baudrate=115200; s.timeout=1; s.dtr=False; s.rts=False; s.open()

t=time.time()
with open(out,'a') as f:
    while time.time()-t<dur:
        l=s.readline().decode(errors='replace').rstrip()
        if l: f.write(f"{time.strftime('%H:%M:%S')} {l}\n"); f.flush()
