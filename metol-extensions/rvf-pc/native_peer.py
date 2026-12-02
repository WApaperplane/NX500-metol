"""Measure the NX500 factory Remote Viewfinder stream from a real external WLAN peer."""
import argparse
from contextlib import contextmanager
import datetime as dt
import http.client
import json
import math
from pathlib import Path
import re
import queue
import socket
import subprocess
import struct
import threading
import time
from urllib.parse import urlsplit
import xml.etree.ElementTree as ET
from factory_mode import Notifications,wireless_camera

SERVICE='urn:schemas-upnp-org:service:ContentDirectory:1'
SMP=re.compile(r'/smp_\d{1,5}_\Z')
LIMIT=512*1024
TOOL_VERSION='2026.11.21.4'
READY_WAIT=120.0
FIRST_PACKET_WAIT=60.0
MODE_POLL=8.0
STREAM_IDLE=10.0
HEARTBEAT_INTERVAL=1.5
SSDP_TARGET=('239.255.255.250',1900)
SSDP_INTERVAL=4.0

def remaining(deadline, message):
    left=deadline-time.monotonic()
    if left<=0:raise TimeoutError(message)
    return left

class CameraHTTPError(ValueError):
    def __init__(self,stage,status):
        super().__init__(f'{stage} HTTP {status}')
        self.status=status

def diagnostic_url(url):
    if url is None:return None
    if '@' in url:return '<address with user information omitted>'
    return url.split('?',1)[0].split('#',1)[0][:512]

def endpoint(url, camera, stream=False, *, description=False):
    if len(url)>1024 or any(ord(c)<33 or ord(c)==127 for c in url):
        raise ValueError('Invalid characters in factory endpoint')
    p=urlsplit(url)
    path=p.path or '/'
    if stream:
        good_path=path in ('/livestream.avi','/qvga_livestream.avi','/livestream_mjpg.avi','/qvga_livestream_mjpg.avi')
    else:
        good_path=SMP.fullmatch(path) or (description and path in ('/','/DeviceDescription.xml','/ServerDeviceDescription.xml'))
    if not (p.scheme=='http' and p.hostname==camera and p.port and 1024<=p.port<=65535 and good_path) or p.username is not None or p.password is not None or p.query or p.fragment:
        raise ValueError('Unexpected factory endpoint')
    return p.port,path

def ssdp_location(packet):
    header, separator, _=packet.partition(b'\r\n\r\n')
    if len(packet)>4096 or not separator or b'\x00' in header:
        raise ValueError('Invalid SSDP headers')
    first, *lines=header.decode('iso-8859-1').split('\r\n')
    if first.split()[:2] not in (['HTTP/1.1','200'],['HTTP/1.0','200']):
        raise ValueError('Not an SSDP search reply')
    relevant={}
    for line in lines:
        name, colon, value=line.partition(':')
        if not colon:
            raise ValueError('Malformed SSDP header')
        name=name.lower()
        if name not in ('st','location'):
            continue
        if name in relevant:
            raise ValueError('Duplicate SSDP header')
        relevant[name]=value.strip()
    target=relevant.get('st','').lower()
    if target not in (SERVICE.lower(),'upnp:rootdevice','urn:schemas-upnp-org:device:mediaserver:1') and not target.startswith('uuid:'):
        raise ValueError('Unrelated SSDP service')
    location=relevant.get('location')
    if not location:
        raise ValueError('Missing SSDP Location')
    return location

@contextmanager
def ssdp_socket(local_ip,report):
    sock=None
    try:
        sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
        sock.bind((local_ip,0))
        sock.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_IF,socket.inet_aton(local_ip))
        sock.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,1)
        sock.setblocking(False)
    except OSError as exc:
        report['socket_error']=str(exc)
        if sock is not None:sock.close()
        sock=None
    try:yield sock
    finally:
        if sock is not None:sock.close()

def ssdp_reply(sock,peer,report):
    for _ in range(16):
        try:packet,sender=sock.recvfrom(4097)
        except BlockingIOError:return None
        except OSError as exc:
            report['socket_error']=str(exc)
            return None
        if sender[0]!=peer.ip:
            report['other_sender_ignored']+=1
            continue
        report['camera_replies']+=1
        try:
            location=ssdp_location(packet)
            address=endpoint(location,peer.ip,description=True)
        except ValueError as exc:
            report['last_rejection']=str(exc)
            report['rejected_camera_replies']+=1
            continue
        return location,address
    return None

def fields(xml, tag):
    return [n for n in xml.iter() if n.tag.rsplit('}',1)[-1]==tag]

def parse_xml(body):
    if len(body)>32768 or b'<!DOCTYPE' in body.upper() or b'<!ENTITY' in body.upper() or b'\x00' in body:raise ValueError('Invalid factory XML')
    return ET.fromstring(body)

def control_path(body):
    paths=[]
    for service in fields(parse_xml(body),'service'):
        if any(n.text==SERVICE for n in fields(service,'serviceType')):
            paths.extend(n.text or '' for n in fields(service,'controlURL'))
    if len(paths)!=1 or not SMP.fullmatch(paths[0]):raise ValueError('Factory ContentDirectory control URL missing')
    return paths[0]

def video_url(body):
    root=parse_xml(body);roots=[root]
    for n in root.iter():
        text=(n.text or '').strip()
        if text.startswith('<') and 'StreamUrl' in text:roots.append(parse_xml(text.encode()))
    available={}
    for root in roots:
        for stream in fields(root,'StreamUrl'):
            for item in stream:
                name=item.tag.rsplit('}',1)[-1]
                if name in ('QualityHighUrl','QualityLowUrl','QualityHighMjpgUrl','QualityLowMjpgUrl') and item.text:
                    if name in available:raise ValueError('Duplicate factory stream URL')
                    available[name]=item.text.strip()
    for name in ('QualityHighUrl','QualityLowUrl','QualityHighMjpgUrl','QualityLowMjpgUrl'):
        if name in available:return name,available[name],list(available)
    raise ValueError('Factory StreamUrl table missing')

class FactoryAVI:
    """224-byte NX500 cDlnaWriter header, followed by bounded FourCC chunks."""
    def __init__(self):
        self.buf=bytearray();self.header=None;self.pad=False

    def feed(self,data):
        self.buf.extend(data);b=self.buf
        if self.header is None:
            if len(b)<224:return
            signatures={0:b'RIFF',8:b'AVI ',12:b'LIST',20:b'hdrl',24:b'avih',88:b'LIST',96:b'strl',100:b'strh',108:b'vids',164:b'strf',212:b'LIST',220:b'movi'}
            if any(b[i:i+len(sig)]!=sig for i,sig in signatures.items()):raise ValueError('Unexpected original AVI header or codec')
            codec=bytes(b[112:116]);
            if codec not in (b'MJPG',b'H264') or b[188:192]!=codec:raise ValueError('Inconsistent factory codec')
            w,h=struct.unpack_from('<II',b,64);scale,rate=struct.unpack_from('<II',b,128)
            if (w,h)!=struct.unpack_from('<II',b,176) or not (0<w<=720 and 0<h<=480 and scale and 5<=rate/scale<=100):raise ValueError('Invalid factory AVI format')
            self.header=dict(codec=codec.decode(),width=w,height=h,rate=rate,scale=scale,nominal_fps=rate/scale,avih_usec=struct.unpack_from('<I',b,32)[0]);del b[:224]
        while b:
            if self.pad:
                self.pad=False
                if b[0]==0:del b[:1];continue
            if len(b)<8:return
            tag=bytes(b[:4]);size=struct.unpack_from('<I',b,4)[0]
            if tag not in (b'00dc',b'00db',b'JUNK',b'01wb') or not 0<size<=LIMIT:raise ValueError('Invalid original AVI chunk')
            if len(b)<size+8:return
            packet=bytes(b[8:8+size]);del b[:8+size];self.pad=bool(size&1)
            if tag in (b'00dc',b'00db'):
                if self.header['codec']=='MJPG' and not valid_jpeg(packet,self.header['width'],self.header['height']):raise ValueError('Invalid or truncated original JPEG')
                yield packet

def valid_jpeg(data,w,h):
    if not data.startswith(b'\xff\xd8') or not data.endswith(b'\xff\xd9'):return False
    p=2;sof=scan=entropy=False
    while p<len(data):
        if entropy:
            p=data.find(b'\xff',p)
            if p<0:return False
        if data[p]!=255:return False
        while p<len(data) and data[p]==255:p+=1
        if p>=len(data):return False
        marker=data[p];p+=1
        if entropy and (marker==0 or 208<=marker<=215):continue
        if marker==217:return sof and scan and p==len(data)
        if marker in (0,1,216) or 208<=marker<=215 or p+2>len(data):return False
        entropy=False;size=int.from_bytes(data[p:p+2],'big')
        if size<2 or p+size>len(data):return False
        if marker in (192,193,194):
            if sof or size<11 or data[p+2]!=8 or struct.unpack_from('>HH',data,p+3)!=(h,w):return False
            sof=True
        if marker==218:
            if not sof or size<6:return False
            scan=entropy=True
        p+=size
    return False

class Peer:
    def __init__(self,ip,report,local_ip,mac,progress=None):
        self.ip=ip
        self.report=report
        self.start=time.monotonic()
        self.mode_port=7788
        self.local_ip=local_ip
        self.mac=mac.lower()
        self.callback_port=7789
        self.progress=progress
        # NX500 uses the combined RVF/MobileLink device name. Both requests
        # identify this PC using the address of the same connected Wi-Fi adapter.
        self.mode_agent=f'SEC_MODE_{self.mac.upper()}'
        self.service_agent=f'SEC_RVF_ML_{self.mac}'

    def phase(self,name,text):
        self.report['stage']=name
        if self.progress:self.progress(text)

    def open(self,port,path,method='GET',headers=None,body=None,*,deadline):
        conn=http.client.HTTPConnection(self.ip,port,timeout=min(8,remaining(deadline,'Camera connection timed out')),source_address=(self.local_ip,0))
        try:
            conn.connect();transport=conn.sock;source=transport.getsockname()[0]
            if source==self.ip:raise ValueError('Run from an external device on the camera Wi-Fi')
            self.report['source_ip']=source
            transport.settimeout(remaining(deadline,'Waiting for camera response'))
            conn.request(method,path,body=body,headers={'User-Agent':self.service_agent,'Access-Method':'manual','Connection':'close',**(headers or {})})
            return conn,conn.getresponse(),transport
        except BaseException:
            conn.close();raise

    def call(self,stage,port,path,headers=None,body=None,header_only=False,*,deadline=None):
        if deadline is None:deadline=time.monotonic()+6
        item={'stage':stage,'at_s':round(time.monotonic()-self.start,3)};self.report['steps'].append(item)
        conn=res=None
        try:
            conn,res,transport=self.open(port,path,'HEAD' if header_only else 'POST' if body else 'GET',headers,body,deadline=deadline)
            item['http']=res.status
            h={k.lower():v.strip() for k,v in res.getheaders()};item['operation']=h.get('operation-mode')
            if stage in ('alive','byebye'):item['default_url']=diagnostic_url(h.get('default-url'))
            if res.status==401:
                challenge=h.get('www-authenticate','').split()
                item['http_challenge_scheme']=challenge[0][:32] if challenge else None
            if res.status!=200:raise CameraHTTPError(stage,res.status)
            data=bytearray()
            while not header_only and not res.isclosed():
                transport.settimeout(remaining(deadline,f'{stage} response timed out'))
                part=res.read1(min(8192,32769-len(data)))
                if not part:break
                data.extend(part)
                if len(data)>32768:raise ValueError('Response too large')
            return h,bytes(data)
        except (OSError,ValueError,http.client.HTTPException) as exc:
            item['error']=str(exc) or type(exc).__name__
            raise
        finally:
            item['finished_s']=round(time.monotonic()-self.start,3)
            if res is not None:res.close()
            if conn is not None:conn.close()

    def mode(self,action,*,deadline=None):
        if action not in ('alive','byebye'):raise ValueError('Unknown registration action')
        headers={
            'User-Agent':self.mode_agent,
            'Access-Method':'manual',
            'NTS':action,
            'Content-Length':'0',
            'HOST-Address':self.local_ip,
            'HOST-Mac':self.mac,
            'HOST-port':str(self.callback_port),
            'HOST-PNumber':'none',
            'CALLBACK':f'<http://{self.local_ip}:{self.callback_port}/eventCallback>',
        }
        h,_=self.call(action,self.mode_port,'/mode/control',headers,header_only=True,deadline=deadline)
        if h.get('server','').lower()!='sec mode server':raise ValueError('Unexpected camera mode server')
        return h

    def soap(self,control,action,*,deadline=None):
        args='<Duration>5</Duration>' if action=='HeartBeat' else '<GPSINFO>UNKNOWN</GPSINFO>'
        xml=(f'<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body><u:{action} xmlns:u="{SERVICE}">{args}</u:{action}></s:Body></s:Envelope>').encode()
        return self.call(action,*control,{'SOAPACTION':f'"{SERVICE}#{action}"','Content-Type':'text/xml; charset=utf-8'},xml,deadline=deadline)[1]

def wait_for_description(peer,callback,reply,deadline):
    """Both RVF mode and an advertised description are needed in this registration."""
    report={'queries':0,'camera_replies':0,'other_sender_ignored':0,'rejected_camera_replies':0}
    with ssdp_socket(peer.local_ip,report) as discovery:
        return find_description(peer,callback,reply,deadline,discovery,report)

def find_description(peer,callback,reply,deadline,discovery,report):
    trace=peer.report['readiness']=[]
    mode=reply.get('operation-mode','').lower()
    url=reply.get('default-url')
    idle_address=None
    source='registration'
    next_poll=time.monotonic()+MODE_POLL
    next_search=0.0
    request=(
        'M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n'
        'MAN: "ssdp:discover"\r\nMX: 3\r\nST: ssdp:all\r\n'
        f'User-Agent: {peer.service_agent}\r\nAccess-Method: manual\r\n\r\n'
    ).encode('ascii')
    while True:
        note={'at_s':round(time.monotonic()-peer.start,3),'source':source,'mode':mode,
              'default_url':diagnostic_url(url)}
        trace.append(note)
        if mode not in ('idle','rvf'):
            raise ValueError('Camera left Remote Viewfinder or selected another mode: '+(mode or '(missing)'))
        if mode=='idle':idle_address=url
        advertised=url or (idle_address if source=='callback' and mode=='rvf' else None)
        if mode=='rvf' and advertised and advertised.strip().lower()!='unavailable':
            try:desc=endpoint(advertised.strip(),peer.ip,description=True)
            except ValueError as exc:note['address_status']=str(exc)
            else:
                note['address_status']='ready'
                note['used_url']=diagnostic_url(advertised)
                peer.report['description_source']=source
                return desc
        if 'address_status' not in note:
            note['address_status']='waiting_for_mode' if mode=='idle' else 'waiting_for_address'
        if mode=='rvf':
            peer.report['ssdp']=report
        message='Registration accepted; no usable RVF description via Default-URL, callback or SSDP'
        while True:
            left=remaining(deadline,message)
            if mode=='rvf' and discovery is not None:
                now=time.monotonic()
                if now>=next_search:
                    try:
                        discovery.sendto(request,SSDP_TARGET)
                        report['queries']+=1
                    except OSError as exc:report['socket_error']=str(exc)
                    next_search=now+SSDP_INTERVAL
                found=ssdp_reply(discovery,peer,report)
                if found is not None:
                    location,desc=found
                    report['location']=diagnostic_url(location)
                    trace.append(dict(at_s=round(time.monotonic()-peer.start,3),source='ssdp',mode='rvf',
                                      address_status='ready',used_url=report['location']))
                    peer.report['description_source']='ssdp'
                    return desc
            until_poll=next_poll-time.monotonic()
            if until_poll>0:
                wait=min(left,until_poll)
                if mode=='rvf' and discovery is not None:wait=min(wait,0.2)
                try:mode,url=callback.events.get(timeout=wait)
                except queue.Empty:continue
                source='callback'
                break
            next_poll=time.monotonic()+MODE_POLL
            if peer.progress:peer.progress(f'等待取景地址，正在查找原厂服务，还剩 {math.ceil(left)} 秒。')
            try:reply=peer.mode('alive',deadline=min(deadline,time.monotonic()+4))
            except CameraHTTPError as exc:
                if exc.status!=503:raise
                continue
            except (TimeoutError,ConnectionError):
                continue
            mode=reply.get('operation-mode','').lower()
            url=reply.get('default-url')
            source='status'
            break

def while_warming(request,deadline,stage):
    """A service can advertise its endpoint before the socket is listening."""
    while True:
        remaining(deadline,stage+' readiness timed out')
        try:return request()
        except CameraHTTPError as exc:
            if exc.status!=503:raise
        except (ConnectionRefusedError,ConnectionResetError,http.client.RemoteDisconnected):
            pass
        time.sleep(min(2,remaining(deadline,stage+' readiness timed out')))

@contextmanager
def heartbeats(peer,control):
    # The camera uses a five-second lease. Reading the first AVI bytes may block.
    stop=threading.Event()
    errors=[]
    def run():
        while not stop.wait(HEARTBEAT_INTERVAL):
            try:peer.soap(control,'HeartBeat',deadline=time.monotonic()+3)
            except CameraHTTPError as exc:
                if exc.status==503:continue
                errors.append(exc)
                return
            except (TimeoutError,ConnectionError):
                continue
            except (OSError,ValueError,http.client.HTTPException) as exc:
                errors.append(exc)
                return
    worker=threading.Thread(target=run,name='nx500-rvf-heartbeat',daemon=True)
    worker.start()
    try:yield errors
    finally:
        stop.set()
        worker.join()

def decode_h264(path,samples,fmt,out,report):
    import av
    from fractions import Fraction
    # Decode after receiving, so PC decoding time stays outside the measured interval.
    dec=av.CodecContext.create('h264','r');frames=[]
    def collect(batch):
        for frame in batch:
            if (frame.width,frame.height)!=(fmt['width'],fmt['height']) or frame.is_corrupt:raise ValueError('H264 decode geometry or corruption')
            if not frames:frame.to_image().save(out/'first-decoded.png')
            frames.append(frame.pts)
    with path.open('rb') as raw:
        for i,(t,size) in enumerate(samples):
            packet=av.Packet(raw.read(size));packet.pts=i;packet.time_base=Fraction(1,1000);collect(dec.decode(packet))
        collect(dec.decode(None))
    if not frames or len(set(frames))!=len(frames) or any(i is None or i<0 or i>=len(samples) for i in frames):raise ValueError('Decoded H264 frames lack distinct input packet timestamps')
    report['decoded_format']='H264';return sorted(samples[i][0]for i in frames)

def capture(peer,control,stream,out,seconds,first_packet_wait=FIRST_PACKET_WAIT):
    report=peer.report;avi=FactoryAVI();samples=[];jpeg_times=[];octets=0;raw=None;target=out/'original.h264'
    start=time.monotonic()
    startup_deadline=start+first_packet_wait
    sample_end=None
    last=start
    conn=response=None
    def open_stream():
        connection,res,sock=peer.open(*stream,deadline=startup_deadline)
        report['stream_http']=res.status
        if res.status not in (200,206):
            res.close();connection.close()
            raise CameraHTTPError('Stream',res.status)
        return connection,res,sock
    try:
        peer.phase('stream_headers',f'已取得取景地址，等待首帧数据，最多 {first_packet_wait:g} 秒。')
        with heartbeats(peer,control) as errors:
            conn,response,transport=while_warming(open_stream,startup_deadline,'Stream')
            report['media_type']=response.getheader('Content-Type')
            report['http_transfer_encoding']=response.getheader('Transfer-Encoding')
            report['stream_headers_s']=round(time.monotonic()-start,3)
            report['stage']='first_packet'
            while True:
                if errors:raise errors[0]
                if sample_end is None:
                    deadline=startup_deadline
                    timeout_message='Timed out waiting for the first complete original video packet'
                else:
                    deadline=min(sample_end,last+STREAM_IDLE)
                    if time.monotonic()>=sample_end and sample_end<=last+STREAM_IDLE:break
                    timeout_message='Original video stopped delivering complete packets'
                transport.settimeout(remaining(deadline,timeout_message))
                try:data=response.read1(65536)
                except TimeoutError as exc:
                    if sample_end is not None and deadline==sample_end and time.monotonic()>=sample_end:break
                    raise TimeoutError(timeout_message) from exc
                arrival=time.monotonic()
                if sample_end is not None and arrival>=sample_end and sample_end<=last+STREAM_IDLE:break
                if arrival>deadline:raise TimeoutError(timeout_message)
                if not data:
                    if sample_end is not None and arrival>=sample_end and sample_end<=last+STREAM_IDLE:break
                    raise EOFError('Factory stream ended early')
                for packet in avi.feed(data):
                    t=round(arrival-start,6);octets+=len(packet)
                    if octets>48*1024*1024 or len(samples)>=2200:raise ValueError('Sample size exceeded')
                    if avi.header['codec']=='MJPG':
                        if not samples:(out/'first-original.jpg').write_bytes(packet)
                        jpeg_times.append(t)
                    else:
                        if raw is None:raw=target.open('xb')
                        raw.write(packet)
                    if sample_end is None:
                        sample_end=arrival+seconds
                        peer.phase('sampling',f'已收到首个完整视频包，开始测量 {seconds:g} 秒。')
                    samples.append((t,len(packet)));last=arrival
                report['format']=avi.header
    finally:
        if response is not None:response.close()
        if conn is not None:conn.close()
        report['payload_bytes']=octets;report['packet_samples']=samples;report['format']=avi.header
        if raw is not None:
            raw.close()
            try:arrivals=decode_h264(target,samples,avi.header,out,report)
            except Exception as error:arrivals=[];report['decode_error']=str(error)
        else:arrivals=jpeg_times
        report['frame_arrivals_s']=arrivals;report['frames']=len(arrivals)
        span=arrivals[-1]-arrivals[0] if len(arrivals)>=2 else 0
        report['received_fps']=(len(arrivals)-1)/span if span>=1 else None
        report['first_frame_s']=arrivals[0] if arrivals else None;report['different_arrival_times']=len(set(arrivals))
    if not report['frames']:raise ValueError('Original packets arrived without a verified decoded frame')

def measure(peer,out,seconds,wait_for_mode=READY_WAIT,first_packet_wait=FIRST_PACKET_WAIT):
    r=peer.report;registered=False
    r['receiver_version']=TOOL_VERSION
    r['timeouts_s']=dict(registration=wait_for_mode,service_readiness=wait_for_mode,configuration=wait_for_mode,first_video_packet=first_packet_wait,stream_idle=STREAM_IDLE)
    r['measurement_window_s']=seconds
    try:
        with Notifications(peer.local_ip,peer.ip,peer.callback_port) as callback:
            peer.callback_port=callback.port;r['local_callback_port']=callback.port
            try:
                peer.phase('registration',f'等待相机确认连接，最多 {wait_for_mode:g} 秒。')
                reply=peer.mode('alive',deadline=time.monotonic()+wait_for_mode);registered=True
                deadline=time.monotonic()+wait_for_mode
                peer.phase('rvf_readiness',f'相机已接受连接，等机身进入取景并公布地址，最多 {wait_for_mode:g} 秒。')
                desc=wait_for_description(peer,callback,reply,deadline)
                peer.phase('description','相机已公布服务地址，正在读取取景配置。若机身显示登记提示，请确认自己的电脑。')
                r['description_endpoint']=dict(port=desc[0],path=desc[1])
                deadline=time.monotonic()+wait_for_mode
                _,xml=while_warming(lambda:peer.call('description',*desc,deadline=deadline),deadline,'Description')
                control=desc[0],control_path(xml)
                r['stage']='stream_configuration'
                info=while_warming(lambda:peer.soap(control,'GetInfomation',deadline=deadline),deadline,'Stream configuration')
                name,url,available=video_url(info);r['selected_stream_field']=name;r['advertised_stream_fields']=available
                r['selected_stream_url']=diagnostic_url(url)
                capture(peer,control,endpoint(url,peer.ip,True),out,seconds,first_packet_wait)
                r['sample_completed']=True;r['stage']='complete'
            finally:
                r['mode_notifications']=list(callback.trace)
                if registered:
                    try:r['cleanup']['byebye']=peer.mode('byebye',deadline=time.monotonic()+5).get('operation-mode')
                    except (OSError,ValueError,http.client.HTTPException) as exc:r['cleanup']['byebye']=str(exc)
    except (OSError,ValueError,EOFError,ET.ParseError,http.client.HTTPException,KeyboardInterrupt) as exc:
        r['error']=str(exc) or type(exc).__name__
        r['failed_stage']=r.get('stage','callback_listener')

def wait_seconds(text):
    value=float(text)
    if not math.isfinite(value) or not 1<=value<=600:raise argparse.ArgumentTypeError('Use a duration of 1 to 600 seconds')
    return value

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--camera',help='Confirm a camera gateway address manually');parser.add_argument('--out',type=Path,default=Path.home()/'NX500-RVF-results')
    parser.add_argument('--wait-seconds',type=wait_seconds,default=READY_WAIT,help='Registration, readiness and configuration time in seconds per phase (default 120)')
    parser.add_argument('--first-frame-seconds',type=wait_seconds,default=FIRST_PACKET_WAIT,help='Time for stream startup and the first complete packet (default 60)')
    opts=parser.parse_args()
    print(f'NX500 原厂取景接收器 {TOOL_VERSION}。请在机身选择 MOBILE → Remote Viewfinder，用这台电脑加入相机 Wi-Fi。',flush=True)
    folder=opts.out/dt.datetime.now(dt.timezone.utc).strftime('%Y%m%d-%H%M%S-%fZ');folder.mkdir(parents=True)
    result=dict(kind='NX500_EXTERNAL_STOCK_RVF',receiver_version=TOOL_VERSION,steps=[],cleanup={},frames=0,frame_arrivals_s=[],sample_completed=False)
    try:
        camera,local_ip,mac=wireless_camera(opts.camera);result['camera']=camera
        peer=Peer(camera,result,local_ip,mac,lambda msg:print(msg,flush=True))
        measure(peer,folder,15,opts.wait_seconds,opts.first_frame_seconds)
    except (OSError,ValueError,RuntimeError,subprocess.SubprocessError) as exc:result['error']=str(exc)
    (folder/'measurement.json').write_text(json.dumps(result,indent=2)+'\n','utf8')
    print('Factory frames:',result['frames'],'Received fps:',result.get('received_fps'),'Result:',result.get('error','sample completed'),'\nReport:',folder/'measurement.json')
    return 0 if result['sample_completed'] else 1
if __name__=='__main__':raise SystemExit(main())
