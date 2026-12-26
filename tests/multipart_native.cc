// SPDX-License-Identifier: LGPL-3.0-only
// Functional tests for the incremental reader. Use a private, empty directory.
#include "MultipartReader.hh"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

using navajo::MultipartReader;
using std::string;
static void check(bool ok) {
    if (!ok) throw std::runtime_error("multipart assertion failed");
}

static const string type = "Multipart/Form-Data; charset=utf-8; Boundary = \"abc\"";
static const string field = "--abc\r\nContent-Disposition: form-data; name=\"tag\"\r\n\r\n";
static const string file = "--abc\r\ncontent-disposition: form-data; name=file; filename=\"a;b.bin\"\r\n"
                           "Content-Type: application/octet-stream\r\n\r\n";
static const string data = string("a\0b",3) + "\r\n--abcX\r\n--abc--fake\r\n--ab";
static const string body = field + "one\r\n" + file + data + "\r\n" + field +
                           "two\r\n" + file + "\r\n--abc--\r\n";

static string contents(const string& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good());
    return string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static void roundtrip(const string& dir, const string& input, size_t split, bool singles=false) {
    string path, empty;
    {
        MultipartReader reader(type, dir, 20480);
        if (singles) {
            for (char c : input) reader.feed(&c, 1);
        } else {
            reader.feed(input.data(), split);
            reader.feed(input.data()+split, input.size()-split);
        }
        auto* form = reader.finish();
        auto parts = form->parts();
        auto files = form->parts(true);
        check(parts.size()==4 && files.size()==2);
        check(parts[0]->text()=="one" && parts[2]->text()=="two");
        check(form->find("file",true)==files[0] && form->find("missing")==nullptr);
        check(!form->find("tag",true) && files[0]->filename()=="a;b.bin");
        check(files[0]->contentType()=="application/octet-stream");
        path = files[0]->path();
        empty = files[1]->path();
        check(files[0]->size()==data.size() && contents(path)==data);
        check(files[1]->size()==0 && contents(empty).empty());
        struct stat st;
        check(::stat(path.c_str(),&st)==0 && !(st.st_mode & 0077));
        MPFD::Field* legacy = form->GetField("file");
        check(legacy && legacy->GetType()==MPFD::Field::FileType);
        check(legacy->GetTempFileName()==path && form->GetFieldsMap().size()==2);
    }
    check(::access(path.c_str(), F_OK)!=0 && ::access(empty.c_str(), F_OK)!=0);
}

static void reject(const string& dir, const string& input, int status,
                   const string& header=type, long limit=20480) {
    try {
        MultipartReader reader(header,dir,limit);
        reader.feed(input.data(),input.size());
        reader.finish();
    } catch (const MultipartReader::Error& e) {
        check(e.status==status);
        return;
    }
    throw std::runtime_error("invalid form accepted");
}

int main(int argc, char** argv) {
    check(argc==2);
    const string dir=argv[1];
    for (size_t split=0; split<=body.size(); ++split) roundtrip(dir,body,split);
    roundtrip(dir,body,0,true);
    roundtrip(dir,body.substr(0,body.size()-2),1);
    roundtrip(dir,"preamble\r\n"+body+"epilogue",5);
    reject(dir,body,400,"multipart/form-data");
    reject(dir,body,400,type+"; boundary=other");
    reject(dir,file+data,400);
    reject(dir,body,413,type,32);
    reject(dir,field+string(1048577,'x')+"\r\n--abc--",413);
    string many;
    for (int i=0; i<257; ++i) many+=field+"\r\n";
    reject(dir,many+"--abc--",413);
    reject(dir+"/absent",body,500);
    {
        MultipartReader interrupted(type,dir,20480);
        interrupted.feed(body.data(),body.size()-6);
    }
    std::cout << "OK: " << body.size()+1 << " splits, single bytes, duplicate names, "
              << "binary files, limits and cleanup\n";
}
