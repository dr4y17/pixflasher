#include "../src/decomp.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static int64_t rd(void*c,void*b,int64_t n){return fread(b,1,n,(FILE*)c);}
static int sk(void*c,uint64_t o){return fseeko((FILE*)c,o,SEEK_SET);}
static FILE*out; static int sink(void*c,const uint8_t*p,size_t n){fwrite(p,1,n,out);return 0;}
int main(int a,char**v){FILE*f=fopen(v[1],"rb");fseeko(f,0,SEEK_END);uint64_t fs=ftello(f);
DReader r={rd,sk,f};ImgInfo ii;char err[256]="";int e=img_probe(&r,fs,&ii,err);
printf("kind=%d out=%llu exact=%d %s e=%d %s\n",ii.kind,(unsigned long long)ii.outSize,ii.outExact,ii.zipName,e,err);
out=fopen(v[2],"wb");volatile uint64_t cons=0;e=img_decode(&r,&ii,sink,0,0,&cons,err);fclose(out);printf("dec=%d %s consumed=%llu\n",e,err,(unsigned long long)cons);return e;}
