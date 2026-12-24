/* SPDX-License-Identifier: GPL-2.0-only
 * GWSNDT.C - the sound of HDMI and DisplayPort monitors on Windows: the driver's outputs, the
 * wave devices, a tone (with "s" 48 kHz stereo, else 22 kHz 8 bit mono) and its position. */
#include <windows.h>
#include <mmsystem.h>
#include "../../src/COMMON/SND/GWSND.H"
static char o[6000]; static int n;
#define P(...) n+=wsprintfA(o+n,__VA_ARGS__)
int WINAPI WinMain(HINSTANCE a,HINSTANCE b,LPSTR c,int d){ static const char*base[]={"GWVIRT0","GWAMD0","GWNV0","GWINTEL0","GPUWIN0"}; int i,k; static struct{GWSND_REQ r;GWSND_OUT o[8];}x; DWORD z; HANDLE f;
 for(i=0;i<5;i++){ char s[30]; HANDLE h; wsprintfA(s,"\\\\.\\%s",base[i]); h=CreateFileA(s,GENERIC_READ|GENERIC_WRITE,3,0,3,0,0); if(h==INVALID_HANDLE_VALUE){P("%s: error %d\n",s,GetLastError());continue;}
  ZeroMemory(&x,sizeof x); x.r.magic=GWSND_MAGIC; x.r.op=0; k=DeviceIoControl(h,(0x22u<<16)|(0x904u<<2)|3u,&x,sizeof x,&x,sizeof x,&z,0); P("%s: ioctl %d err %d result %d n %d",s,k,k?0:GetLastError(),x.r.result,x.r.n); for(k=0;k<(int)x.r.n;k++) P(" [%s present %d ch %d 24 %d rates %x]",x.o[k].name,x.o[k].present,x.o[k].channels,x.o[k].bits24,x.o[k].rates); P("\n"); CloseHandle(h); }
 P("wave devices: %d\n",waveOutGetNumDevs()); for(i=0;i<(int)waveOutGetNumDevs();i++){ WAVEOUTCAPSA w; k=waveOutGetDevCapsA(i,&w,sizeof w); P(" %d: %d %s formats %x ch %d\n",i,k,w.szPname,w.dwFormats,w.wChannels);} 
 if(waveOutGetNumDevs()){ HWAVEOUT h; WAVEFORMATEX w={1,1,22050,22050,1,8,0}; static BYTE t[22050*2]; WAVEHDR q={0}; DWORD t0; MMTIME m; int kk;
  if(c[0]=='s'){ w.nChannels=2;w.nSamplesPerSec=48000;w.wBitsPerSample=16;w.nBlockAlign=4;w.nAvgBytesPerSec=192000; for(i=0;i<(int)sizeof t/4;i++){ ((short*)t)[2*i]=(i%96<48)?8000:-8000; ((short*)t)[2*i+1]=(i%48<24)?4000:-4000; } } else for(i=0;i<(int)sizeof t;i++) t[i]=(BYTE)((i%50<25)?178:78);
  k=waveOutOpen(&h,0,&w,0,0,0); P("open %d\n",k); if(!k){ q.lpData=(LPSTR)t;q.dwBufferLength=sizeof t; waveOutPrepareHeader(h,&q,sizeof q); t0=GetTickCount(); P("write %d\n",waveOutWrite(h,&q,sizeof q)); for(kk=0;kk<5;kk++){ Sleep(200); m.wType=TIME_SAMPLES; waveOutGetPosition(h,&m,sizeof m); P(" %d ms: sample %d\n",GetTickCount()-t0,m.u.sample);} while(!(q.dwFlags&WHDR_DONE)&&GetTickCount()-t0<8000) Sleep(1); P("done after %d ms, flags %x\n",GetTickCount()-t0,q.dwFlags); waveOutReset(h); waveOutUnprepareHeader(h,&q,sizeof q); P("close %d\n",waveOutClose(h)); } }
 f=CreateFileA("C:\\SNDT.TXT",GENERIC_WRITE,0,0,2,0,0); WriteFile(f,o,n,&z,0); CloseHandle(f); MessageBoxA(0,o,"sndt",0); return 0; }
