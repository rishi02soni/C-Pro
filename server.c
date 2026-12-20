#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PORT 8080
#define BUF_SIZE 65536
#define SESSION_MINUTES 480

static sqlite3 *db;
static pthread_mutex_t db_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef struct { int fd; } client_arg;

static void db_exec(const char *sql) {
    char *err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "SQLite error: %s\n", err ? err : "unknown");
        sqlite3_free(err);
    }
}
static void init_db(void) {
    if (sqlite3_open("students.db", &db) != SQLITE_OK) {
        fprintf(stderr, "Cannot open database\n"); exit(1);
    }
    sqlite3_busy_timeout(db, 5000);
    db_exec("PRAGMA journal_mode=WAL;");
    db_exec("PRAGMA foreign_keys=ON;");
    db_exec("CREATE TABLE IF NOT EXISTS users(id INTEGER PRIMARY KEY, username TEXT UNIQUE NOT NULL, password TEXT NOT NULL, role TEXT NOT NULL DEFAULT 'admin');");
    db_exec("CREATE TABLE IF NOT EXISTS students(id INTEGER PRIMARY KEY AUTOINCREMENT, roll_no TEXT UNIQUE NOT NULL, name TEXT NOT NULL, email TEXT, phone TEXT, course TEXT NOT NULL, semester TEXT, gender TEXT, dob TEXT, address TEXT, status TEXT NOT NULL DEFAULT 'Active', created_at TEXT DEFAULT CURRENT_TIMESTAMP);");
    db_exec("CREATE TABLE IF NOT EXISTS attendance(id INTEGER PRIMARY KEY AUTOINCREMENT, student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE, attendance_date TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN ('Present','Absent','Late')), UNIQUE(student_id, attendance_date));");
    db_exec("CREATE TABLE IF NOT EXISTS sessions(token TEXT PRIMARY KEY, user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE, expires_at INTEGER NOT NULL);");
    sqlite3_stmt *st = NULL;
    sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM users", -1, &st, NULL);
    int count = 0;
    if (sqlite3_step(st) == SQLITE_ROW) count = sqlite3_column_int(st,0);
    sqlite3_finalize(st);
    if (count == 0) {
        sqlite3_prepare_v2(db, "INSERT INTO users(username,password,role) VALUES('admin','admin123','admin')", -1, &st, NULL);
        sqlite3_step(st); sqlite3_finalize(st);
    }
}
static void send_response(int fd, int code, const char *status, const char *type, const char *body, const char *extra) {
    char header[2048];
    int n = snprintf(header,sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nX-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
        "Cache-Control: no-store\r\n%s\r\n",
        code,status,type,strlen(body),extra?extra:"");
    send(fd,header,(size_t)n,0); send(fd,body,strlen(body),0);
}
static void json(int fd,int code,const char *body,const char *extra) {
    send_response(fd,code,code==200?"OK":code==201?"Created":code==400?"Bad Request":code==401?"Unauthorized":code==404?"Not Found":code==409?"Conflict":"Server Error","application/json; charset=utf-8",body,extra);
}
static void url_decode(char *s) {
    char *p=s,*q=s;
    while(*p) {
        if(*p=='+'){*q++=' ';p++;}
        else if(*p=='%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            char h[3]={p[1],p[2],0}; *q++=(char)strtol(h,NULL,16); p+=3;
        } else *q++=*p++;
    }
    *q=0;
}
static void get_param(const char *body,const char *key,char *out,size_t cap) {
    out[0]=0; if(!body)return;
    char *copy=strdup(body); if(!copy)return;
    char *save=NULL;
    for(char *part=strtok_r(copy,"&",&save);part;part=strtok_r(NULL,"&",&save)) {
        char *eq=strchr(part,'='); if(!eq)continue; *eq=0;
        if(strcmp(part,key)==0){snprintf(out,cap,"%s",eq+1);url_decode(out);break;}
    }
    free(copy);
}
static void esc(const unsigned char *s,char *out,size_t cap) {
    size_t j=0;
    for(size_t i=0;s && s[i] && j+7<cap;i++) {
        unsigned char c=s[i];
        if(c=='"'||c=='\\'){out[j++]='\\';out[j++]=(char)c;}
        else if(c=='\n'){out[j++]='\\';out[j++]='n';}
        else if(c=='\r'){out[j++]='\\';out[j++]='r';}
        else if(c<32) continue;
        else out[j++]=(char)c;
    }
    out[j]=0;
}
static void random_token(char *out,size_t n) {
    static const char chars[]="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    srand((unsigned int)(time(NULL)^getpid()^rand()));
    for(size_t i=0;i<n-1;i++) out[i]=chars[rand()%(sizeof(chars)-1)];
    out[n-1]=0;
}
static int authenticated(const char *cookie,char *username,size_t usize) {
    if(!cookie || !*cookie)return 0;
    char token[256]=""; const char *p=strstr(cookie,"sid=");
    if(!p)return 0; p+=4; size_t i=0;
    while(*p && *p!=';' && i<sizeof(token)-1)token[i++]=*p++;
    sqlite3_stmt *st=NULL; int ok=0;
    pthread_mutex_lock(&db_mutex);
    sqlite3_prepare_v2(db,"SELECT u.username FROM sessions s JOIN users u ON u.id=s.user_id WHERE s.token=? AND s.expires_at>?",-1,&st,NULL);
    sqlite3_bind_text(st,1,token,-1,SQLITE_TRANSIENT); sqlite3_bind_int64(st,2,(sqlite3_int64)time(NULL));
    if(sqlite3_step(st)==SQLITE_ROW){snprintf(username,usize,"%s",sqlite3_column_text(st,0));ok=1;}
    sqlite3_finalize(st); pthread_mutex_unlock(&db_mutex);
    return ok;
}
static void serve_file(int fd,const char *path,const char *type) {
    FILE *f=fopen(path,"rb");
    if(!f){send_response(fd,404,"Not Found","text/plain","Not found","");return;}
    fseek(f,0,SEEK_END);long len=ftell(f);rewind(f);
    char h[512];int n=snprintf(h,sizeof(h),"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n\r\n",type,len);
    send(fd,h,(size_t)n,0);char chunk[8192];size_t r;
    while((r=fread(chunk,1,sizeof(chunk),f))>0)send(fd,chunk,r,0);
    fclose(f);
}
static void handle_api(int fd,const char *method,const char *path,const char *body,const char *cookie) {
    char a[512],b[512],c[512],d[512],e[512],f[512],g[512],h[512],user[128]="";
    if(strcmp(path,"/api/login")==0 && strcmp(method,"POST")==0) {
        get_param(body,"username",a,sizeof(a));get_param(body,"password",b,sizeof(b));
        sqlite3_stmt *st=NULL;int valid=0,uid=0;
        pthread_mutex_lock(&db_mutex);
        sqlite3_prepare_v2(db,"SELECT id FROM users WHERE username=? AND password=?",-1,&st,NULL);
        sqlite3_bind_text(st,1,a,-1,SQLITE_TRANSIENT);sqlite3_bind_text(st,2,b,-1,SQLITE_TRANSIENT);
        if(sqlite3_step(st)==SQLITE_ROW){uid=sqlite3_column_int(st,0);valid=1;}sqlite3_finalize(st);
        pthread_mutex_unlock(&db_mutex);
        if(!valid){json(fd,401,"{\"error\":\"Invalid username or password\"}",NULL);return;}
        char token[65];random_token(token,sizeof(token));
        pthread_mutex_lock(&db_mutex);
        sqlite3_prepare_v2(db,"INSERT INTO sessions(token,user_id,expires_at) VALUES(?,?,?)",-1,&st,NULL);
        sqlite3_bind_text(st,1,token,-1,SQLITE_TRANSIENT);sqlite3_bind_int(st,2,uid);sqlite3_bind_int64(st,3,(sqlite3_int64)time(NULL)+SESSION_MINUTES*60);
        sqlite3_step(st);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
        char extra[512];snprintf(extra,sizeof(extra),"Set-Cookie: sid=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=%d\r\n",token,SESSION_MINUTES*60);
        json(fd,200,"{\"ok\":true,\"username\":\"admin\"}",extra);return;
    }
    if(strcmp(path,"/api/logout")==0 && strcmp(method,"POST")==0) {
        char token[256]="";const char *p=strstr(cookie?cookie:"","sid=");
        if(p){p+=4;size_t i=0;while(*p&&*p!=';'&&i<255)token[i++]=*p++;}
        sqlite3_stmt *st=NULL;pthread_mutex_lock(&db_mutex);sqlite3_prepare_v2(db,"DELETE FROM sessions WHERE token=?",-1,&st,NULL);sqlite3_bind_text(st,1,token,-1,SQLITE_TRANSIENT);sqlite3_step(st);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
        json(fd,200,"{\"ok\":true}","Set-Cookie: sid=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0\r\n");return;
    }
    if(!authenticated(cookie,user,sizeof(user))){json(fd,401,"{\"error\":\"Please sign in\"}",NULL);return;}
    if(strcmp(path,"/api/me")==0){json(fd,200,"{\"username\":\"admin\",\"role\":\"Administrator\"}",NULL);return;}
    if(strcmp(path,"/api/stats")==0){
        int total=0,active=0,course=0,today=0;sqlite3_stmt *st=NULL;
        pthread_mutex_lock(&db_mutex);
        sqlite3_prepare_v2(db,"SELECT COUNT(*),SUM(status='Active'),COUNT(DISTINCT course) FROM students",-1,&st,NULL);
        if(sqlite3_step(st)==SQLITE_ROW){total=sqlite3_column_int(st,0);active=sqlite3_column_int(st,1);course=sqlite3_column_int(st,2);}sqlite3_finalize(st);
        sqlite3_prepare_v2(db,"SELECT COUNT(*) FROM attendance WHERE attendance_date=date('now','localtime') AND status='Present'",-1,&st,NULL);
        if(sqlite3_step(st)==SQLITE_ROW)today=sqlite3_column_int(st,0);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
        char out[256];snprintf(out,sizeof(out),"{\"total\":%d,\"active\":%d,\"courses\":%d,\"presentToday\":%d}",total,active,course,today);json(fd,200,out,NULL);return;
    }
    if(strcmp(path,"/api/students")==0 && strcmp(method,"GET")==0){
        char q[256]="";get_param(body,"q",q,sizeof(q));
        char out[50000]="[";int first=1;sqlite3_stmt *st=NULL;
        pthread_mutex_lock(&db_mutex);
        const char *sql="SELECT id,roll_no,name,email,phone,course,semester,status FROM students WHERE name LIKE ? OR roll_no LIKE ? OR course LIKE ? ORDER BY id DESC LIMIT 500";
        sqlite3_prepare_v2(db,sql,-1,&st,NULL);char like[300];snprintf(like,sizeof(like),"%%%s%%",q);
        sqlite3_bind_text(st,1,like,-1,SQLITE_TRANSIENT);sqlite3_bind_text(st,2,like,-1,SQLITE_TRANSIENT);sqlite3_bind_text(st,3,like,-1,SQLITE_TRANSIENT);
        while(sqlite3_step(st)==SQLITE_ROW){
            char vals[7][1024];for(int k=0;k<7;k++)esc(sqlite3_column_text(st,k+1),vals[k],sizeof(vals[k]));
            char item[4096];snprintf(item,sizeof(item),"%s{\"id\":%d,\"rollNo\":\"%s\",\"name\":\"%s\",\"email\":\"%s\",\"phone\":\"%s\",\"course\":\"%s\",\"semester\":\"%s\",\"status\":\"%s\"}",first?"":",",sqlite3_column_int(st,0),vals[0],vals[1],vals[2],vals[3],vals[4],vals[5],vals[6]);
            if(strlen(out)+strlen(item)<sizeof(out)-2)strcat(out,item);first=0;
        }
        sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);strcat(out,"]");json(fd,200,out,NULL);return;
    }
    if(strcmp(path,"/api/students")==0 && strcmp(method,"POST")==0){
        get_param(body,"rollNo",a,sizeof(a));get_param(body,"name",b,sizeof(b));get_param(body,"email",c,sizeof(c));get_param(body,"phone",d,sizeof(d));get_param(body,"course",e,sizeof(e));get_param(body,"semester",f,sizeof(f));get_param(body,"gender",g,sizeof(g));get_param(body,"dob",h,sizeof(h));
        if(!*a||!*b||!*e){json(fd,400,"{\"error\":\"Roll number, name and course are required\"}",NULL);return;}
        sqlite3_stmt *st=NULL;pthread_mutex_lock(&db_mutex);
        sqlite3_prepare_v2(db,"INSERT INTO students(roll_no,name,email,phone,course,semester,gender,dob) VALUES(?,?,?,?,?,?,?,?)",-1,&st,NULL);
        const char *v[]={a,b,c,d,e,f,g,h};for(int i=0;i<8;i++)sqlite3_bind_text(st,i+1,v[i],-1,SQLITE_TRANSIENT);
        int rc=sqlite3_step(st);sqlite3_finalize(st);int id=(int)sqlite3_last_insert_rowid(db);pthread_mutex_unlock(&db_mutex);
        if(rc!=SQLITE_DONE){json(fd,409,"{\"error\":\"Roll number already exists or data is invalid\"}",NULL);return;}
        char out[100];snprintf(out,sizeof(out),"{\"ok\":true,\"id\":%d}",id);json(fd,201,out,NULL);return;
    }
    if(strncmp(path,"/api/students/",14)==0){
        int id=atoi(path+14);if(id<=0){json(fd,400,"{\"error\":\"Invalid student ID\"}",NULL);return;}
        sqlite3_stmt *st=NULL;
        if(strcmp(method,"DELETE")==0){
            pthread_mutex_lock(&db_mutex);sqlite3_prepare_v2(db,"DELETE FROM students WHERE id=?",-1,&st,NULL);sqlite3_bind_int(st,1,id);sqlite3_step(st);int changed=sqlite3_changes(db);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
            json(fd,changed?200:404,changed?"{\"ok\":true}":"{\"error\":\"Student not found\"}",NULL);return;
        }
        if(strcmp(method,"PUT")==0){
            get_param(body,"rollNo",a,sizeof(a));get_param(body,"name",b,sizeof(b));get_param(body,"email",c,sizeof(c));get_param(body,"phone",d,sizeof(d));get_param(body,"course",e,sizeof(e));get_param(body,"semester",f,sizeof(f));get_param(body,"status",g,sizeof(g));
            if(!*a||!*b||!*e){json(fd,400,"{\"error\":\"Roll number, name and course are required\"}",NULL);return;}
            pthread_mutex_lock(&db_mutex);sqlite3_prepare_v2(db,"UPDATE students SET roll_no=?,name=?,email=?,phone=?,course=?,semester=?,status=? WHERE id=?",-1,&st,NULL);
            const char *v[]={a,b,c,d,e,f,g};for(int i=0;i<7;i++)sqlite3_bind_text(st,i+1,v[i],-1,SQLITE_TRANSIENT);sqlite3_bind_int(st,8,id);int rc=sqlite3_step(st);int changed=sqlite3_changes(db);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
            if(rc!=SQLITE_DONE){json(fd,409,"{\"error\":\"Roll number already exists\"}",NULL);return;}
            json(fd,changed?200:404,changed?"{\"ok\":true}":"{\"error\":\"Student not found\"}",NULL);return;
        }
    }
    if(strcmp(path,"/api/attendance")==0 && strcmp(method,"POST")==0){
        get_param(body,"studentId",a,sizeof(a));get_param(body,"date",b,sizeof(b));get_param(body,"status",c,sizeof(c));
        if(!*a||!*b||!(strcmp(c,"Present")==0||strcmp(c,"Absent")==0||strcmp(c,"Late")==0)){json(fd,400,"{\"error\":\"Invalid attendance details\"}",NULL);return;}
        sqlite3_stmt *st=NULL;pthread_mutex_lock(&db_mutex);sqlite3_prepare_v2(db,"INSERT INTO attendance(student_id,attendance_date,status) VALUES(?,?,?) ON CONFLICT(student_id,attendance_date) DO UPDATE SET status=excluded.status",-1,&st,NULL);
        sqlite3_bind_int(st,1,atoi(a));sqlite3_bind_text(st,2,b,-1,SQLITE_TRANSIENT);sqlite3_bind_text(st,3,c,-1,SQLITE_TRANSIENT);int rc=sqlite3_step(st);sqlite3_finalize(st);pthread_mutex_unlock(&db_mutex);
        json(fd,rc==SQLITE_DONE?200:400,rc==SQLITE_DONE?"{\"ok\":true}":"{\"error\":\"Could not save attendance\"}",NULL);return;
    }
    json(fd,404,"{\"error\":\"Endpoint not found\"}",NULL);
}
static void *client_thread(void *arg) {
    int fd=((client_arg*)arg)->fd;free(arg);
    char req[BUF_SIZE];int n=(int)recv(fd,req,sizeof(req)-1,0);if(n<=0){close(fd);return NULL;}req[n]=0;
    char method[16]="",path[256]="";sscanf(req,"%15s %255s",method,path);
    char query[1024]=""; char *qm=strchr(path,'?');
    if(qm){snprintf(query,sizeof(query),"%s",qm+1);*qm=0;}
    char *body=strstr(req,"\r\n\r\n");if(body){*body=0;body+=4;}else body="";
    if(strcmp(method,"GET")==0 && query[0]) body=query;
    char cookie[1024]="";char *cp=strcasestr(req,"Cookie:");if(cp){cp+=7;while(*cp==' ')cp++;char *end=strstr(cp,"\r\n");if(end){size_t l=(size_t)(end-cp);if(l>=sizeof(cookie))l=sizeof(cookie)-1;memcpy(cookie,cp,l);}}
    if(strncmp(path,"/api/",5)==0)handle_api(fd,method,path,body,cookie);
    else if(strcmp(path,"/")==0||strcmp(path,"/index.html")==0)serve_file(fd,"public/index.html","text/html; charset=utf-8");
    else if(strcmp(path,"/styles.css")==0)serve_file(fd,"public/styles.css","text/css; charset=utf-8");
    else if(strcmp(path,"/app.js")==0)serve_file(fd,"public/app.js","application/javascript; charset=utf-8");
    else send_response(fd,404,"Not Found","text/plain","Not found","");
    close(fd);return NULL;
}
int main(void) {
    init_db();int server=socket(AF_INET,SOCK_STREAM,0);if(server<0){perror("socket");return 1;}
    int yes=1;setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_addr.s_addr=INADDR_ANY;addr.sin_port=htons(PORT);
    if(bind(server,(struct sockaddr*)&addr,sizeof(addr))<0||listen(server,64)<0){perror("bind/listen");return 1;}
    printf("Student Management System running at http://localhost:%d\nDefault login: admin / admin123\n",PORT);
    while(1){int fd=accept(server,NULL,NULL);if(fd<0)continue;client_arg *a=malloc(sizeof(*a));a->fd=fd;pthread_t t;pthread_create(&t,NULL,client_thread,a);pthread_detach(t);}
    return 0;
}
