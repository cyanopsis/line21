"""A stand-in for Line21's web server, to open and test the dashboard (page.html) without the box.

All values are made up. Usage: python3 tools/mock_server.py PORT ['key=json,...']   e.g. 'state="paused",cc="none"'
PIN 1234. See tools/clip_check.js.
"""
import json,sys,time,urllib.parse
from http.server import HTTPServer,BaseHTTPRequestHandler
import os
import re
ROOT=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..')
PAGE=os.path.join(ROOT,'page.html')
VERSION=re.search(r'LINE21_VERSION "([^"]+)"',open(os.path.join(ROOT,'version.h')).read()).group(1)
S={'logged':True,'source':0,'hidden':False,'state':'playing','clock':3415000,'t0':time.time(),'line':188,'font':0,'size':0,'yellow':0,'box':1,'interlace':1,'caps':0,
   'cc':'found','view':'In sync','dot':3,'menu':False,'syncBad':0,'ccHigh':47,'auto':True,'clockShown':False,'mode':'Auto'}
if len(sys.argv)>2:
    for kv in sys.argv[2].split(','):
        k,v=kv.split('='); S[k]=json.loads(v)
FILES=[{'slot':0,'name':'Innerspace (Swedish).srt','count':1412,'enc':'UTF-8','size':100352,'fp':812,'sides':2,'log':False},
 {'slot':1,'name':'Edward Scissorhands (Swedish).srt','count':1107,'enc':'Windows-1252','size':77824,'fp':400,'sides':1,'log':False},
 {'slot':2,'name':'Beverly Hills Cop (Swedish).srt','count':1290,'enc':'UTF-8','size':86016,'fp':300,'sides':1,'log':False},
 {'slot':3,'name':'cc-2026-12-15_2049.srt','count':640,'enc':'UTF-8','size':40960,'fp':0,'sides':0,'log':False},
 {'slot':5,'name':'line21-log-2026-12-15_2150.txt','count':0,'enc':'UTF-8','size':131072,'fp':0,'sides':0,'log':True},{'slot':6,'name':'line21-log-2026-12-15_2205.txt','count':0,'enc':'UTF-8','size':98000,'fp':0,'sides':0,'log':True}]
SIDES={0:{'slot':0,'current':True,'playingUnknown':False,'speed':1,'speedText':'','fileEnd':7000000,'sides':[
  {'nr':1,'start':-2000,'end':3239000,'endBy':'next','confirmed':1500,'need':1200,'maxMs':3239000,'green':True,'playing':False,'captions':412},
  {'nr':2,'start':3239000,'end':7000000,'endBy':'file','confirmed':700,'need':1200,'maxMs':4811000,'green':False,'playing':True,'captions':140}]},
 1:{'slot':1,'current':False,'playingUnknown':False,'speed':1,'speedText':'','fileEnd':6000000,'sides':[{'nr':1,'start':1000,'end':6000000,'endBy':'file','confirmed':1300,'need':1200,'maxMs':0,'green':True,'playing':False}]},
 2:{'slot':2,'current':False,'playingUnknown':False,'speed':1,'speedText':'','fileEnd':6000000,'sides':[{'nr':1,'start':3084000,'end':6000000,'endBy':'file','confirmed':720,'need':1200,'maxMs':0,'green':False,'playing':False}]}}
class H(BaseHTTPRequestHandler):
    def log_message(self,*a): pass
    def send(self,code,body,ct='application/json'):
        b=body.encode() if isinstance(body,str) else body
        self.send_response(code);self.send_header('Content-Type',ct);self.send_header('Content-Length',str(len(b)));self.end_headers();self.wfile.write(b)
    def status(self):
        clk=S['clock']+(int((time.time()-S['t0'])*1000) if S['state']=='playing' else 0)
        text=[] if S['source']==-2 else ['A first line of subtitles,','and the second one.']
        return {'version':VERSION,'half':'A','source':S['source'],'state':S['state'],'clock':clk,'offset':S.get('offset',1500),'record':S.get('rec',0)>=1,'recording':S.get('rec',0)==2,'recorded':214,'damaged':0,'bytes':0,
         'files':1,'max':262144,'cc':True,'ccState':S['cc'],'ccOk':30,'ccErr':0,'ccHigh':S['ccHigh'],'buttons':9,'learning':False,'menu':S['menu'],'disc':S.get('disc',True),'auto':S['auto'],
         'clockShown':S['clockShown'],'sync':'in sync','fingerprint':812,'sideStart':3239000,'sideStarts':2,'mem':41000,'memLow':16400,'hidden':S['hidden'],'syncBad':S['syncBad'],
         'pin':'1234','dot':S['dot'],'view':S['view'],'disclog':{'on':False,'seconds':0,'bytes':0,'max':131072,'part':1,'marks':0,'last':'line21-log-2026-12-12_2210.txt'},
         'net':'HomeNet','ap':{'on':S.get('apon',False),'ssid':'Line21-0000','phones':1,'left':812,'ch':11,'here':S.get('here',False)},'text':text,'look':{'line':S['line'],'maxLine':220,'font':S['font'],'yellow':S['yellow'],'box':S['box'],'interlace':S['interlace'],'caps':S['caps'],'size':S['size'],'fonts':['Modern','Teletext','VCR']}}
    def do_GET(self): self.route('GET')
    def do_POST(self): self.route('POST')
    def route(self,m):
        u=urllib.parse.urlparse(self.path);q=dict(urllib.parse.parse_qsl(u.query));p=u.path
        if p=='/': return self.send(200,open(PAGE,'rb').read(),'text/html; charset=utf-8')
        if p=='/login':
            if q.get('code')=='1234': S['logged']=True; return self.send(200,'ok','text/plain')
            return self.send(403,'Wrong PIN. It is shown on the TV at startup and in the TV menu.','text/plain')
        if not S['logged']: return self.send(401,'Enter the PIN. It is shown on the TV at startup and in the TV menu.','text/plain')
        if p=='/status': return self.send(200,json.dumps(self.status()))
        if p=='/sync': return self.send(200,json.dumps({'mode':S['mode'],'state':'in sync','n':20,'need':20,'score':9.4,'seconds':0,'now':1000,'nr':3,'speed':1.0,'speedText':'','by':'fingerprint',
            'events':[{'t':900,'x':'+12.3 s (fingerprint)'},{'t':500,'x':'found at 0:41:10'}]}))
        if p=='/system': return self.send(200,json.dumps({'flash':4194304,'fw':876000,'fwPart':1302528,'half':'A','filesUsed':317000,'files':5,'filesTotal':1572864,'settings':4096,'ram':532480,'free':41000,'low':15152,'c0':[2136,8192,True],'c1':[5188,12288],'net':[12404,24000,True],'conn':[12,12]}))
        if p=='/files': return self.send(200,json.dumps({'files':FILES,'count':len(FILES),'used':450000,'total':1572864,'free':1050000,'max':262144,'fpMax':5000}))
        if p=='/sides': return self.send(200,json.dumps(SIDES.get(int(q['slot']),{'sides':[]})))
        if p=='/sidenumber':   # the labels follow in the film's order from the side given
            d=SIDES.get(int(q['slot']));ss=d['sides'] if d else []
            k=[i for i,x in enumerate(ss) if x['start']==int(q['start'])]
            if not k: return self.send(404,'That side is not known for this file.')
            for i,x in enumerate(ss): x['label']=int(q['nr'])+i-k[0]
            d['numbered']=True
            return self.send(200,'Saved as side %s.'%q['nr'])
        if p=='/wifi' and m=='GET':
            W=S.setdefault('W',{'scanning':False,'nets':[],'try':'none','name':'','why':'','addr':'http://192.168.1.50','pin':'1234','net':'HomeNet'})
            if W['scanning'] and time.time()-S['ts']>1.0:
                W['scanning']=False;W['nets']=[{'n':'HomeNet','s':4,'o':False},{'n':'Neighbor 5G','s':2,'o':False},{'n':'Cafe Open','s':1,'o':True}]
            if W['try']=='joining' and time.time()-S['tj']>1.5:
                W['try']=S.get('outcome','joined');W['why']='wrong password?' if W['try']=='failed' else ''
            return self.send(200,json.dumps(W))
        if p=='/wifi':
            W=S.setdefault('W',{'scanning':False,'nets':[],'try':'none','name':'','why':'','addr':'http://192.168.1.50','pin':'1234','net':'HomeNet'})
            if q.get('cmd')=='scan': W['scanning']=True;W['nets']=[];S['ts']=time.time()
            if q.get('cmd')=='join':
                body=self.rfile.read(int(self.headers.get('Content-Length','0'))).decode()
                b=dict(urllib.parse.parse_qsl(body,keep_blank_values=True));S['lastbody']=b
                W['try']='joining';W['name']=b['n'];S['tj']=time.time()
            return self.send(200,'OK','text/plain')
        if p=='/control':
            c=q.get('cmd')
            if c=='source': S['source']=int(q['slot'])
            if c=='subs': S['hidden']=q.get('on')=='0'
            if c=='look': S[{'yellow':'yellow'}.get(q['k'],q['k'])]=int(q['v'])
            if c=='adjust': S['clock']+=int(q['ms']); S['offset']=S.get('offset',0)+int(q['ms'])
            if c=='reset': S['clock']=0; S['t0']=time.time(); S['offset']=0
            if c=='syncmode': S['view']='Magic Sync off' if q['v']=='2' else 'In sync'; S['dot']=0 if q['v']=='2' else 3; S['mode']='Off' if q['v']=='2' else 'Auto'
            if c=='setupinfo': return self.send(200,'Line21-0000\nK7QM4R2XWP','text/plain')
            if c=='update' and not S.get('usb',True): return self.send(409,'Connect Line21 to a computer first. If it is connected, try another USB cable: some only carry power.','text/plain')
            if c=='newcode': return self.send(200,'7302','text/plain') if q.get('old')=='1234' else self.send(403,'That is not the current PIN. Nothing was changed.','text/plain')
            return self.send(200,'OK','text/plain')
        self.send(200,'OK','text/plain')
HTTPServer(('127.0.0.1',int(sys.argv[1])),H).serve_forever()
