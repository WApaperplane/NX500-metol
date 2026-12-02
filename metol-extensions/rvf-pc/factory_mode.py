"""Normal NX500 mode notifications on the actual external Wi-Fi interface."""
import http.server
import ipaddress
import json
import queue
import re
import subprocess
import threading
import xml.etree.ElementTree as ET

def wireless_camera(address=None):
    # Read the selected physical wireless adapter. Never substitute a stored phone identity.
    script=r'''$ErrorActionPreference='Stop'
$rows = @(foreach($n in [Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces()) {
 if($n.NetworkInterfaceType -ne 'Wireless80211' -or $n.OperationalStatus -ne 'Up'){continue}
 $p=$n.GetIPProperties();foreach($a in $p.UnicastAddresses){
  if($a.Address.AddressFamily -ne 'InterNetwork'){continue}
  $gates=@($p.GatewayAddresses | Where-Object {$_.Address.AddressFamily -eq 'InterNetwork'} | ForEach-Object {$_.Address.ToString()})
  if(!$gates.Count){$gates=@('')}
  foreach($g in $gates){[PSCustomObject]@{ ip=$a.Address.ToString(); mask=$a.IPv4Mask.ToString(); gateway=$g; mac=$n.GetPhysicalAddress().ToString() }}
 }})
ConvertTo-Json -Compress -InputObject $rows'''
    result=subprocess.run(['powershell.exe','-NoProfile','-Command',script],capture_output=True,check=True,timeout=12)
    candidates=[]
    for row in json.loads(result.stdout):
        ip=row['ip'];host=address or row['gateway']
        if not host:continue
        net=ipaddress.IPv4Network((ip,row['mask']),strict=False);target=ipaddress.IPv4Address(host)
        if target not in net or target in (net.network_address,net.broadcast_address) or str(target)==ip:continue
        if not any(target in ipaddress.ip_network(n)for n in ('192.168.0.0/16','10.0.0.0/8','172.16.0.0/12')):continue
        mac=row['mac'].upper()
        if not re.fullmatch('[0-9A-F]{12}',mac) or mac in ('000000000000','FFFFFFFFFFFF'):continue
        item=(str(target),ip,':'.join(mac[i:i+2]for i in range(0,12,2)))
        if item not in candidates:candidates.append(item)
    if len(candidates)!=1:raise ValueError('Connect this PC to the camera Wi-Fi. When no Wi-Fi gateway is supplied, use --camera with the camera address')
    wlan=subprocess.run(['netsh.exe','wlan','show','interfaces'],capture_output=True,check=True,timeout=8).stdout
    ssids=re.findall(rb'^\s*SSID\s*:\s*([^\r\n]+)',wlan,flags=re.M|re.I)
    if len(ssids)!=1 or b'NX500' not in ssids[0].upper():raise ValueError('Windows did not identify an NX500 Wi-Fi network; select the camera SSID shown on its screen')
    return candidates[0]

class Notifications:
    def __init__(self,local_ip,camera_ip,port=7789):
        self.events=queue.Queue(maxsize=16);self.trace=[]
        outer=self
        class Receiver(http.server.BaseHTTPRequestHandler):
            def log_message(self,*args):pass
            def setup(self):
                super().setup();self.connection.settimeout(15)
            def notify(self):
                mode=None;description=self.headers.get('Default-URL')
                try:
                    if self.client_address[0]!=camera_ip or self.path!='/eventCallback':raise ValueError()
                    n=int(self.headers.get('Content-Length','0'))
                    if not 0<n<=8192 or self.headers.get('Transfer-Encoding'):raise ValueError()
                    body=self.rfile.read(n)
                    if len(body)!=n or b'<!' in body or b'\x00' in body:raise ValueError()
                    root=ET.fromstring(body)
                    for el in root.iter():
                        name=el.tag.rsplit('}',1)[-1].lower();value=(el.text or '').strip()
                        if name=='currentmode':mode=value.lower()
                        if name in ('defaulturl','default-url','descriptionurl','description-url'):description=value
                    if mode not in ('rvf','idle','mobilelink','byebye','autoshare','selectivepush','groupshare','mobilebackup'):raise ValueError()
                    if outer.events.full():raise ValueError()
                    outer.events.put_nowait((mode,description));outer.trace.append(mode)
                    code=200
                except (ValueError,ET.ParseError,OSError,queue.Full):code=400
                self.send_response(code);self.send_header('Content-Length','0');self.end_headers()
            do_NOTIFY=do_POST=notify
        class LocalServer(http.server.ThreadingHTTPServer):
            daemon_threads=True
            def verify_request(self,request,client_address):return client_address[0]==camera_ip
        self.server=LocalServer((local_ip,port),Receiver);self.port=self.server.server_port
        self.thread=threading.Thread(target=self.server.serve_forever,daemon=True)
    def __enter__(self):self.thread.start();return self
    def __exit__(self,*exc):self.server.shutdown();self.server.server_close();self.thread.join(2)
