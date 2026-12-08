#include "menu.cpp"
#include "../cheat-source/src/extras_catalog.h"
#include <fstream>
namespace host {
void enter_mod(void*){} void leave_mod(){} void fault_mod(void*) noexcept {}
void log(victory_mod_log_level,const char*){} void trace(std::string_view){}
}
HDC dc;
std::wstring wide(const char* t){
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,t,-1,nullptr,0);
    if(!n)std::exit(2);
    std::wstring out(n,L' ');MultiByteToWideChar(CP_UTF8,0,t,-1,out.data(),n);out.pop_back();return out;
}
HFONT font(float size){return CreateFontW(-int(size),0,0,0,size>=26?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,DEFAULT_PITCH,size>=26?L"Bahnschrift":L"Segoe UI");}
COLORREF color(uint32_t c){return RGB(c>>24,(c>>16)&255,(c>>8)&255);}
void measure(float size,const char* t,float* w,float* h){
    auto f=font(size);auto old=SelectObject(dc,f);auto u=wide(t);SIZE extent{};
    GetTextExtentPoint32W(dc,u.data(),int(u.size()),&extent);*w=float(extent.cx);*h=float(extent.cy);SelectObject(dc,old);DeleteObject(f);
}
void draw(float x,float y,float size,uint32_t c,const char* t){
    auto f=font(size);auto old=SelectObject(dc,f);SetTextColor(dc,color(c));auto u=wide(t);
    TextOutW(dc,int(std::lround(x)),int(std::lround(y)),u.data(),int(u.size()));SelectObject(dc,old);DeleteObject(f);
}
void rect(float x,float y,float w,float h,uint32_t c){
    RECT r{LONG(floor(x)),LONG(floor(y)),LONG(ceil(x+w)),LONG(ceil(y+h))};auto brush=CreateSolidBrush(color(c));FillRect(dc,&r,brush);DeleteObject(brush);
}
int main(){
    constexpr int width=880,height=610;
    BITMAPINFO image{};image.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
    void* bits=nullptr;dc=CreateCompatibleDC(nullptr);auto dib=CreateDIBSection(dc,&image,DIB_RGB_COLORS,&bits,nullptr,0);SelectObject(dc,dib);SetBkMode(dc,TRANSPARENT);
    rect(0,0,width,height,0x273644ff);
    std::vector<menu::Row> rows;
    auto row=[&](const char* label,const char* value){menu::Item item{};item.label=label;item.owner_name="GTA 6 Vice Trainer";menu::Row r{};r.item=rows.size();strcpy_s(r.value,value);menu::items.push_back(item);rows.push_back(r);};
    row("Kategori","< Hareket >");for(const auto& e:extras::features)if(e.page==extras::Movement)row(e.label,e.count?e.choices[1]:"");
    victory_mod_frame frame{};frame.width=width;frame.height=height;frame.draw_text=draw;frame.draw_rect=rect;frame.measure_text=measure;
    menu::selected=1;menu::draw_panel(&frame,rows,{"Nakit $240     Banka $1,500","Konum  134.0, 218.5, 12.0"},extras::features[0].description);
    GdiFlush();BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);header.bfSize=header.bfOffBits+width*height*4;
    std::ofstream out("work/menu-preview.bmp",std::ios::binary);out.write((char*)&header,sizeof(header));out.write((char*)&image.bmiHeader,sizeof(BITMAPINFOHEADER));out.write((char*)bits,width*height*4);
}
