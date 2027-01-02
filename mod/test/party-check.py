"""Run against the i686 party-probe executable, not the game."""
import os, subprocess, sys

def probe(mode, value=None, **extra):
    env = {k:v for k,v in os.environ.items() if not k.startswith(('GTA2_', 'TWOFLY_'))}
    if value is not None:
        env['TWOFLY_LAN'] = value
    if value is not None:
        env['TWOFLY_LAN_PID'] = str(os.getpid())
    if extra.get('TWOFLY_LAN_PID', '') is None:
        del extra['TWOFLY_LAN_PID']
        env.pop('TWOFLY_LAN_PID', None)
    env.update(extra)
    subprocess.run([sys.argv[1], mode], env=env, timeout=8, stdout=subprocess.DEVNULL, check=True)

probe('plain', GTA2_NET_AUTO='host', GTA2_NET_PROTO='steam', GTA2_NET_WHO='friends', GTA2_NET_TYPE='frags', GTA2_NET_LIMIT='20000')
for value in ('invalid', '', 'x'*120):
    probe('invalid', value)
print('PASS absent vs invalid party environment')
import socket, struct, secrets

def local(kind):
    s = socket.socket(socket.AF_INET, kind)
    s.bind(('127.0.0.1', 0))
    s.settimeout(3)
    return s

with local(socket.SOCK_DGRAM) as udp, local(socket.SOCK_STREAM) as tcp:
    tcp.listen()
    key = secrets.token_bytes(8)
    config = f'{udp.getsockname()[1]},{tcp.getsockname()[1]},{0x0a4d0002},{key.hex()}'
    probe('invalid', TWOFLY_LAN_PID=str(os.getpid()))
    probe('owner', config, TWOFLY_LAN_PID=str(os.getpid()+1), GTA2_NET_AUTO='host')
    for bad in (None, '', '0', '-1', '123x', '4294967296'):
        probe('invalid', config, TWOFLY_LAN_PID=bad, GTA2_NET_AUTO='host')
    for target in ('lan:10.77.0.2', 'lan:10.77.0.255', 'lan:localhost', 'steam:1', 'lan:10.77.0.1:445', 'x'*120):
        probe('invalid', config, GTA2_NET_AUTO='join', GTA2_NET_JOIN=target)
    def registration():
        data, addr = udp.recvfrom(1024)
        assert len(data) == 21 + 628  # WSAPROTOCOL_INFOW
        with socket.fromshare(data[21:]) as pin:
            assert pin.getsockname() == ('127.0.0.1', addr[1] if data[12] == 1 else int.from_bytes(data[19:21], 'big'))
            if data[12] == 4:
                assert pin.getsockopt(socket.SOL_SOCKET, socket.SO_ACCEPTCONN)
            else:
                assert pin.getsockopt(socket.SOL_SOCKET, socket.SO_TYPE) == socket.SOCK_DGRAM
        return data[:21], addr
    def packet(kind, port=24680, ip=0, dst=0, token=key):
        return b'TFL1'+token+struct.pack('!BHIH',kind,port,ip,dst)
    probe('guest',config,GTA2_NET_AUTO='join',GTA2_NET_PROTO='steam',GTA2_NET_JOIN='lan:10.77.0.1',GTA2_TEST='1')
    assert registration()[0] == packet(1)
    assert udp.recvfrom(1024)[0] == packet(2, ip=0x0a4d0001, dst=24680)+b'q'
    assert udp.recvfrom(1024)[0] == packet(5)
    print('PASS direct guest launch, single query without a listener')
    def serve():
        data, addr = registration()
        assert data == packet(1)
        assert udp.recvfrom(1024)[0] == packet(2, ip=0x0a4d0001, dst=24680)+b'q'
        for ip, dst, token in [(1,24680,secrets.token_bytes(8)),(3,24680,key),(1,24681,key),(2,24680,key),(1,24680,key)]:
            udp.sendto(packet(3,24680,0x0a4d0000+ip,dst,token)+b'a', addr)
        with tcp.accept()[0] as c:
            c.settimeout(2)
            buf = b''
            while len(buf) < 14:
                part = c.recv(14-len(buf))
                assert part
                buf += part
            assert buf == key+struct.pack('!IH',0x0a4d0001,24688)
            c.sendall(b'\1')
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(1) as pool:
        f = pool.submit(serve)
        probe('join',config,GTA2_NET_AUTO='join',GTA2_NET_JOIN='lan:10.77.0.1')
        f.result()
    assert udp.recvfrom(1024)[0] == packet(5)
    print('PASS targeted JOIN, stale and misdirected UDP, TCP and disconnect')
    probe('host',config,GTA2_NET_AUTO='host')
    assert registration()[0] == packet(1)
    reg = registration()[0]
    assert reg[:-2] == packet(4,24688)[:-2] and int.from_bytes(reg[-2:], 'big')
    assert udp.recvfrom(1024)[0] == packet(6,24688,dst=int.from_bytes(reg[-2:], "big"))
    assert udp.recvfrom(1024)[0] == packet(5)
    print('PASS host registration and withdrawal')
    def lobby():
        assert registration()[0] == packet(1)
        reg = registration()[0]
        assert reg[:-2] == packet(4,24688)[:-2]
        port = int.from_bytes(reg[-2:], 'big')
        # A local process other than the broker must not be a guest.
        subprocess.run([sys.executable,'-c',"import socket,sys; s=socket.create_connection(('127.0.0.1',int(sys.argv[1])),1); s.sendall(bytes([1,0,0,0,110]))",str(port)],stdout=subprocess.DEVNULL,check=True)
        with socket.create_connection(('127.0.0.1',port),2) as c:
            c.sendall(bytes([1,0,0,0,121]))
            assert c.recv(1) == b''
        return reg
    with ThreadPoolExecutor(1) as pool:
        f = pool.submit(lobby)
        probe('lobby',config,GTA2_NET_AUTO='host',GTA2_NET_PROTO='steam',GTA2_NET_TYPE='points',GTA2_NET_LIMIT='20000',GTA2_TEST='1')
        reg = f.result()
    assert udp.recvfrom(1024)[0] == packet(6,24688,dst=int.from_bytes(reg[-2:], "big"))
    assert udp.recvfrom(1024)[0] == packet(5)
    print('PASS HOST LAN override, 20000 points, reject non-broker TCP, frame and shutdown')