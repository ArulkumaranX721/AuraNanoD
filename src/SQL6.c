#include "SQL6.h"
#include "TableManager.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdint.h>

#define S6_MAX_TABLES 32
#define S6_MAX_COLUMNS 16
#define S6_MAX_ROWS 1000
#define S6_NAME 32
#define S6_VALUE 128
#define S6_TYPE 24
#define S6_SCHEMA_FILE "./data/schema.dat"
#define S6_ROWS_FILE "./data/schema_rows.dat"
#define S6_MAGIC 0x4C583653u
#define S6_VERSION 1u

typedef struct { char name[S6_NAME]; char type[S6_TYPE]; } S6Column;
typedef struct { int table_id; char name[64]; int column_count; S6Column columns[S6_MAX_COLUMNS]; } S6Table;
typedef struct { uint32_t magic, version; int count; S6Table tables[S6_MAX_TABLES]; } S6SchemaFile;
typedef struct { int table_id; char values[S6_MAX_COLUMNS][S6_VALUE]; } S6Row;
typedef struct { uint32_t magic, version; int count; S6Row rows[S6_MAX_ROWS]; } S6RowFile;
typedef struct { char text[S6_VALUE]; int quoted; } S6Tok;
#define S6_EXT_NN 2u
#define S6_EXT_UQ 4u
static unsigned s6_flags(int tid,int col);
static S6SchemaFile schema;
static S6RowFile rows;
static int s6_tx_active;
static S6SchemaFile s6_tx_schema;
static S6RowFile s6_tx_rows;

#define S6_INDEX_FILE "./data/schema_indexes.dat"
#define S6_INDEX_MAGIC 0x58313249u
#define S6_INDEX_MAX (S6_MAX_ROWS * S6_MAX_COLUMNS)
typedef struct { int tid, col, row_no; char value[S6_VALUE]; } S6IndexEntry;
typedef struct { uint32_t magic; int count; S6IndexEntry entries[S6_INDEX_MAX]; } S6IndexFile;
static int s6_index_ready;
static int s6_index_rebuild(void);
static int s6_index_lookup(int tid, int col, const char *value,
                           int *row_numbers, int capacity);

static int ieq(const char *a,const char *b) { while(*a&&*b){if(tolower((unsigned char)*a)!=tolower((unsigned char)*b))return 0;a++;b++;}return *a==*b; }
static void copy_text(char *dst,size_t cap,const char *src){if(!cap)return;size_t n=strlen(src);if(n>=cap)n=cap-1;memcpy(dst,src,n);dst[n]=0;}
static int save_schema(void){ if(s6_tx_active)return 1; FILE*f=fopen(S6_SCHEMA_FILE,"wb"); if(!f)return 0; int ok=fwrite(&schema,sizeof(schema),1,f)==1; fclose(f); return ok; }
static int save_rows(void){ if(s6_tx_active)return 1; FILE*f=fopen(S6_ROWS_FILE,"wb"); if(!f)return 0; int ok=fwrite(&rows,sizeof(rows),1,f)==1; fclose(f); return ok; }
int sql6_initialize(void){
 FILE*f=fopen(S6_SCHEMA_FILE,"rb"); if(!f){memset(&schema,0,sizeof(schema));schema.magic=S6_MAGIC;schema.version=S6_VERSION;if(!save_schema())return 0;}
 else {S6SchemaFile x;int ok=fread(&x,sizeof(x),1,f)==1;fclose(f);if(!ok||x.magic!=S6_MAGIC||x.version!=S6_VERSION||x.count<0||x.count>S6_MAX_TABLES){puts("Sprint 6: invalid schema metadata.");return 0;}schema=x;}
 f=fopen(S6_ROWS_FILE,"rb"); if(!f){memset(&rows,0,sizeof(rows));rows.magic=S6_MAGIC;rows.version=S6_VERSION;if(!save_rows())return 0;}
 else {S6RowFile x;int ok=fread(&x,sizeof(x),1,f)==1;fclose(f);if(!ok||x.magic!=S6_MAGIC||x.version!=S6_VERSION||x.count<0||x.count>S6_MAX_ROWS){puts("Sprint 6: invalid row storage.");return 0;}rows=x;}
 return 1;
}
static S6Table *find_table(const char*n){for(int i=0;i<schema.count;i++)if(ieq(schema.tables[i].name,n))return &schema.tables[i];return NULL;}
static int col_index(const S6Table*t,const char*n){for(int i=0;i<t->column_count;i++)if(ieq(t->columns[i].name,n))return i;return -1;}
static int numeric(const char*s,double*v){char*e;*v=strtod(s,&e);return s[0]&&*e==0;}
static int starts_ci(const char*s,const char*p){while(*p){if(tolower((unsigned char)*s++)!=tolower((unsigned char)*p++))return 0;}return 1;}
static int tokenize(const char*s,S6Tok*t,int*count){int n=0;while(*s){while(isspace((unsigned char)*s))s++;if(!*s)break;if(*s==';'){s++;continue;}if(n>=256)return 0;memset(&t[n],0,sizeof(t[n]));
 if(*s=='\''){t[n].quoted=1;s++;size_t k=0;while(*s){if(*s=='\''&&s[1]=='\''){if(k+1<S6_VALUE)t[n].text[k++]='\'';s+=2;continue;}if(*s=='\''){s++;break;}if(k+1<S6_VALUE)t[n].text[k++]=*s;s++;}t[n].text[k]=0;n++;continue;}
 if(isalnum((unsigned char)*s)||*s=='_'||*s=='.'){size_t k=0;while(isalnum((unsigned char)*s)||*s=='_'||*s=='.'){if(k+1<S6_VALUE)t[n].text[k++]=*s;s++;}t[n].text[k]=0;n++;continue;}
 t[n].text[0]=*s++;t[n].text[1]=0;if((*t[n].text=='>'||*t[n].text=='<'||*t[n].text=='!'||*t[n].text=='=')&&*s=='='){t[n].text[1]='=';t[n].text[2]=0;s++;}else if(*t[n].text=='<'&&*s=='>'){t[n].text[1]='>';t[n].text[2]=0;s++;}n++;}
 *count=n;return 1;}
static int create_table(S6Tok*t,int n){
 if(n<5||!ieq(t[0].text,"create")||!ieq(t[1].text,"table")||strcmp(t[3].text,"(")!=0){puts("Sprint 6 SQL: expected CREATE TABLE name (column type, ...).");return 1;}
 const char*name=t[2].text;if(find_table(name)){printf("Sprint 6: table already has a schema: %s\n",name);return 1;}
 TM_Table tmTM_Table tm;

if (!table_manager_find(name, &tm))
{
    if (!table_manager_create(name) ||
        !table_manager_find(name, &tm))
    {
        puts("Sprint 6: could not create table.");
        return 1;
    }
}
 if(schema.count>=S6_MAX_TABLES){puts("Sprint 6: maximum schema table count reached.");return 1;}
 S6Table tmp;memset(&tmp,0,sizeof(tmp));tmp.table_id=tm.table_id;copy_text(tmp.name,sizeof(tmp.name),name);int i=4;
 while(i<n&&strcmp(t[i].text,")")!=0){if(tmp.column_count>=S6_MAX_COLUMNS){puts("Sprint 6: too many columns (max 16).");return 1;}S6Column*c=&tmp.columns[tmp.column_count];copy_text(c->name,sizeof(c->name),t[i++].text);if(i>=n){puts("Sprint 6: missing column type.");return 1;}copy_text(c->type,sizeof(c->type),t[i++].text);if(i<n&&strcmp(t[i].text,"(")==0){i++;if(i<n){size_t z=strlen(c->type);if(z+strlen(t[i].text)+3<sizeof(c->type)){strcat(c->type,"(");strcat(c->type,t[i].text);strcat(c->type,")");}i++;}if(i<n&&strcmp(t[i].text,")")==0)i++;}tmp.column_count++;if(i<n&&strcmp(t[i].text,",")==0)i++;else if(i<n&&strcmp(t[i].text,")")!=0){puts("Sprint 6: expected comma between columns.");return 1;}}
 if(tmp.column_count==0){puts("Sprint 6: table needs at least one column.");return 1;}for(int a=0;a<tmp.column_count;a++)for(int b=a+1;b<tmp.column_count;b++)if(ieq(tmp.columns[a].name,tmp.columns[b].name)){puts("Sprint 6: duplicate column name.");return 1;}
 schema.tables[schema.count++]=tmp;if(!save_schema()){schema.count--;puts("Sprint 6: could not save schema.");return 1;}printf("Sprint 6 table created: %s (%d columns)\n",name,tmp.column_count);return 1;
}
static int insert_row(S6Tok*t,int n){if(n<7||!ieq(t[0].text,"insert")||!ieq(t[1].text,"into"))return 0;S6Table*tb=find_table(t[2].text);if(!tb)return 0;if(!ieq(t[3].text,"values")||strcmp(t[4].text,"(")!=0){puts("Sprint 6 INSERT: use INSERT INTO table VALUES (...).");return 1;}if(rows.count>=S6_MAX_ROWS){puts("Sprint 6: row capacity reached (1000).");return 1;}
 S6Row r;memset(&r,0,sizeof(r));r.table_id=tb->table_id;int i=5,c=0;while(i<n&&strcmp(t[i].text,")")!=0){if(c>=tb->column_count){puts("Sprint 6 INSERT: too many values.");return 1;}snprintf(r.values[c],S6_VALUE,"%s",t[i].text);c++;i++;if(i<n&&strcmp(t[i].text,",")==0)i++;else if(i<n&&strcmp(t[i].text,")")!=0){puts("Sprint 6 INSERT: expected comma.");return 1;}}
 if(c!=tb->column_count){printf("Sprint 6 INSERT: expected %d values, got %d.\n",tb->column_count,c);return 1;}
 for(int k=0;k<tb->column_count;k++){
  const char *ty=tb->columns[k].type; double number;
  if((ieq(ty,"INT")||ieq(ty,"INTEGER")||ieq(ty,"BIGINT"))&&!numeric(r.values[k],&number)){printf("Sprint 6 INSERT: column %s requires a numeric value.\n",tb->columns[k].name);return 1;}
  if(starts_ci(ty,"VARCHAR")||starts_ci(ty,"CHAR")){
   const char *open=strchr(ty,'(');if(open){int maxlen=atoi(open+1);if(maxlen>0&&(int)strlen(r.values[k])>maxlen){printf("Sprint 6 INSERT: value too long for column %s (max %d).\n",tb->columns[k].name,maxlen);return 1;}}
  }
 }
 for(int k=0;k<tb->column_count;k++){unsigned fl=s6_flags(tb->table_id,k);if((fl&S6_EXT_NN)&&(!r.values[k][0]||ieq(r.values[k],"NULL"))){printf("INSERT: %s cannot be empty/NULL.\n",tb->columns[k].name);return 1;}if(fl&S6_EXT_UQ)for(int q=0;q<rows.count;q++)if(rows.rows[q].table_id==tb->table_id&&!strcmp(rows.rows[q].values[k],r.values[k])){printf("INSERT: duplicate value for UNIQUE/PRIMARY KEY column %s.\n",tb->columns[k].name);return 1;}}rows.rows[rows.count++]=r;if(!save_rows()){rows.count--;puts("Sprint 6: failed to persist inserted row.");return 1;}if(s6_index_ready&&!s6_index_rebuild())puts("Warning: index rebuild failed; indexed SELECT may fall back to a scan.");printf("1 row inserted into %s.\n",tb->name);return 1;}
static int cmpval(const char*a,const char*b){double x,y;if(numeric(a,&x)&&numeric(b,&y))return x>y?1:x<y?-1:0;return strcmp(a,b);}
static int split_qualified(const char *name, char *table, size_t table_cap,
                           char *column, size_t column_cap)
{
    const char *dot = strchr(name, '.');
    if (!dot || dot == name || dot[1] == '\0') return 0;
    size_t tn = (size_t)(dot - name);
    if (tn >= table_cap || strlen(dot + 1) >= column_cap) return 0;
    memcpy(table, name, tn);
    table[tn] = '\0';
    copy_text(column, column_cap, dot + 1);
    return 1;
}

static int join_resolve_column(const char *name, const S6Table *left,
                               const S6Table *right, int *side, int *column)
{
    char table_name[64], column_name[64];
    if (split_qualified(name, table_name, sizeof(table_name),
                        column_name, sizeof(column_name)))
    {
        if (ieq(table_name, left->name))
        {
            *side = 0;
            *column = col_index(left, column_name);
        }
        else if (ieq(table_name, right->name))
        {
            *side = 1;
            *column = col_index(right, column_name);
        }
        else return 0;
        return *column >= 0;
    }

    int li = col_index(left, name);
    int ri = col_index(right, name);
    if (li >= 0 && ri >= 0) return -1; /* ambiguous */
    if (li >= 0) { *side = 0; *column = li; return 1; }
    if (ri >= 0) { *side = 1; *column = ri; return 1; }
    return 0;
}

/* Sprint 7: basic INNER JOIN ... ON qualified_column = qualified_column. */
static int join_query(S6Tok *t, int n)
{
    int from = -1, join = -1, on = -1;
    for (int i = 1; i < n; i++)
    {
        if (ieq(t[i].text, "from") && from < 0) from = i;
        if (ieq(t[i].text, "join") && join < 0) join = i;
        if (ieq(t[i].text, "on") && on < 0) on = i;
    }
    if (from < 0 || join < 0 || on < 0 ||
        join <= from + 1 || on <= join + 1 || on + 3 >= n)
    {
        puts("Sprint 7 JOIN: expected SELECT ... FROM table1 JOIN table2 ON table1.col = table2.col.");
        return 1;
    }

    S6Table *left = find_table(t[from + 1].text);
    int right_pos = join + 1;
    if (ieq(t[right_pos].text, "inner")) right_pos++;
    if (right_pos >= on) { puts("Sprint 7 JOIN: missing right table."); return 1; }
    S6Table *right = find_table(t[right_pos].text);
    if (!left || !right)
    {
        printf("Sprint 7 JOIN: table not found (%s or %s).\n",
               t[from + 1].text, t[right_pos].text);
        return 1;
    }

    int lside = -1, lcol = -1, rside = -1, rcol = -1;
    int lr = join_resolve_column(t[on + 1].text, left, right, &lside, &lcol);
    int rr = join_resolve_column(t[on + 3].text, left, right, &rside, &rcol);
    if (strcmp(t[on + 2].text, "=") != 0 || lr != 1 || rr != 1 || lside == rside)
    {
        puts("Sprint 7 JOIN: ON must compare one column from each table using '='.");
        return 1;
    }

    int proj_side[32], proj_col[32], pc = 0, star = 0;
    for (int i = 1; i < from;)
    {
        if (strcmp(t[i].text, "*") == 0) { star = 1; i++; break; }
        if (pc >= 32) { puts("Sprint 7 JOIN: too many selected columns."); return 1; }
        int side = -1, col = -1;
        int found = join_resolve_column(t[i].text, left, right, &side, &col);
        if (found == -1) { printf("Sprint 7 JOIN: ambiguous column %s; qualify it with a table name.\n", t[i].text); return 1; }
        if (found != 1) { printf("Sprint 7 JOIN: unknown column %s.\n", t[i].text); return 1; }
        proj_side[pc] = side; proj_col[pc] = col; pc++;
        i++;
        if (i < from && strcmp(t[i].text, ",") == 0) i++;
        else break;
    }
    if (star)
    {
        pc = 0;
        for (int c = 0; c < left->column_count && pc < 32; c++) { proj_side[pc] = 0; proj_col[pc++] = c; }
        for (int c = 0; c < right->column_count && pc < 32; c++) { proj_side[pc] = 1; proj_col[pc++] = c; }
    }
    if (pc == 0) { puts("Sprint 7 JOIN: select at least one column or use '*'."); return 1; }

    /* Basic join intentionally supports the ON clause only in this sprint. */
    int end_on = on + 4;
    if (end_on < n && strcmp(t[end_on].text, ";") == 0) end_on++;
    if (end_on != n)
    {
        puts("Sprint 7 JOIN: WHERE, GROUP BY, ORDER BY and LIMIT with JOIN are planned for a later stage.");
        return 1;
    }

    for (int p = 0; p < pc; p++)
    {
        const S6Table *tb = proj_side[p] == 0 ? left : right;
        printf("%-24s", tb->columns[proj_col[p]].name);
    }
    puts("");
    for (int p = 0; p < pc; p++) printf("------------------------");
    puts("");

    int matched = 0;
    for (int a = 0; a < rows.count; a++)
    {
        if (rows.rows[a].table_id != left->table_id) continue;
        for (int b = 0; b < rows.count; b++)
        {
            if (rows.rows[b].table_id != right->table_id) continue;
            const char *lv = lside == 0 ? rows.rows[a].values[lcol] : rows.rows[b].values[lcol];
            const char *rv = rside == 0 ? rows.rows[a].values[rcol] : rows.rows[b].values[rcol];
            if (cmpval(lv, rv) != 0) continue;
            for (int p = 0; p < pc; p++)
            {
                const S6Row *r = proj_side[p] == 0 ? &rows.rows[a] : &rows.rows[b];
                printf("%-24s", r->values[proj_col[p]]);
            }
            puts("");
            matched++;
        }
    }
    printf("%d row(s) selected.\n", matched);
    return 1;
}

static int row_matches(const S6Table*t,const S6Row*r,int where,const char*wc,const char*op,const char*wv){if(!where)return 1;int ci=col_index(t,wc);if(ci<0){printf("Sprint 6 WHERE: unknown column %s.\n",wc);return 0;}int c=cmpval(r->values[ci],wv);if(!strcmp(op,"="))return c==0;if(!strcmp(op,"!=")||!strcmp(op,"<>"))return c!=0;if(!strcmp(op,">"))return c>0;if(!strcmp(op,"<"))return c<0;if(!strcmp(op,">="))return c>=0;if(!strcmp(op,"<="))return c<=0;return 0;}
static void print_header(S6Table*t,int*proj,int pc,int count){for(int i=0;i<pc;i++)printf("%-18s",count&&i==pc-1?"COUNT(*)":t->columns[proj[i]].name);puts("");for(int i=0;i<pc;i++)printf("------------------");puts("");}
static int select_query(S6Tok*t,int n){if(n<4||!ieq(t[0].text,"select"))return 0;for(int j=1;j<n;j++)if(ieq(t[j].text,"join"))return join_query(t,n);int from=-1;for(int i=1;i<n;i++)if(ieq(t[i].text,"from")){from=i;break;}if(from<0||from+1>=n)return 0;S6Table*tb=find_table(t[from+1].text);if(!tb)return 0;
 int proj[S6_MAX_COLUMNS],pc=0,star=0,count=0;for(int i=1;i<from;){if(strcmp(t[i].text,"*")==0){star=1;i++;break;}if(ieq(t[i].text,"count")&&i+3<from&&strcmp(t[i+1].text,"(")==0&&strcmp(t[i+2].text,"*")==0&&strcmp(t[i+3].text,")")==0){count=1;i+=4;break;}int ci=col_index(tb,t[i].text);if(ci<0){printf("Sprint 6 SELECT: unknown column %s.\n",t[i].text);return 1;}proj[pc++]=ci;i++;if(i<from&&strcmp(t[i].text,",")==0)i++;else break;}
 if(star){pc=tb->column_count;for(int i=0;i<pc;i++)proj[i]=i;}if(count&&pc==0)proj[pc++]=0;
 int where=0,group=-1,order=-1,desc=0,limit=-1;char wc[64]="",op[4]="",wv[S6_VALUE]="";int i=from+2;
 while(i<n){if(ieq(t[i].text,"where")&&i+3<n){where=1;copy_text(wc,sizeof(wc),t[i+1].text);copy_text(op,sizeof(op),t[i+2].text);copy_text(wv,sizeof(wv),t[i+3].text);i+=4;}
 else if(ieq(t[i].text,"group")&&i+2<n&&ieq(t[i+1].text,"by")){group=col_index(tb,t[i+2].text);if(group<0){printf("Sprint 6 GROUP BY: unknown column %s.\n",t[i+2].text);return 1;}i+=3;}
 else if(ieq(t[i].text,"order")&&i+2<n&&ieq(t[i+1].text,"by")){order=col_index(tb,t[i+2].text);if(order<0){printf("Sprint 6 ORDER BY: unknown column %s.\n",t[i+2].text);return 1;}i+=3;if(i<n&&ieq(t[i].text,"desc")){desc=1;i++;}else if(i<n&&ieq(t[i].text,"asc"))i++;}
 else if(ieq(t[i].text,"limit")&&i+1<n){limit=atoi(t[i+1].text);if(limit<0)limit=0;i+=2;}else i++;}
 int ix[S6_MAX_ROWS],m=0;
 int indexed = 0;
 if (where && !strcmp(op, "="))
 {
  int indexed_col = col_index(tb, wc);
  if (indexed_col >= 0 && (s6_flags(tb->table_id, indexed_col) & 8u))
  {
   if (!s6_index_ready && !s6_index_rebuild())
    puts("Sprint 12: index rebuild failed; using table scan.");
   else
   {
    int found = s6_index_lookup(tb->table_id, indexed_col, wv, ix, S6_MAX_ROWS);
    if (found >= 0) { m = found; indexed = 1; }
    else puts("Sprint 12: index read failed; using table scan.");
   }
  }
 }
 if (!indexed)
  for(int r=0;r<rows.count;r++)
   if(rows.rows[r].table_id==tb->table_id&&row_matches(tb,&rows.rows[r],where,wc,op,wv))
    ix[m++]=r;
 if(group>=0&&count){printf("%-18s%-18s\n",tb->columns[group].name,"COUNT(*)");printf("------------------------------------\n");int used[S6_MAX_ROWS]={0};for(int a=0;a<m;a++){int ri=ix[a];if(used[ri])continue;int cnt=0;for(int b=a;b<m;b++)if(!strcmp(rows.rows[ix[b]].values[group],rows.rows[ri].values[group])){cnt++;used[ix[b]]=1;}printf("%-18s%-18d\n",rows.rows[ri].values[group],cnt);}return 1;}
 if(count&&group<0){printf("COUNT(*)\n--------\n%d\n",m);printf("1 row(s) selected.\n");return 1;}
 if(order>=0)for(int a=0;a<m;a++)for(int b=a+1;b<m;b++){int c=cmpval(rows.rows[ix[a]].values[order],rows.rows[ix[b]].values[order]);if((!desc&&c>0)||(desc&&c<0)){int z=ix[a];ix[a]=ix[b];ix[b]=z;}}
 if(limit>=0&&m>limit) m=limit;
 print_header(tb,proj,pc,count);
 for(int a=0;a<m;a++){
  S6Row*r=&rows.rows[ix[a]];
  if(count) printf("%-18d\n",1);
  else { for(int p=0;p<pc;p++) printf("%-18s",r->values[proj[p]]); puts(""); }
 }
 printf("%d row(s) selected.\n",m);return 1;}

/* Sprint 8: ALTER TABLE ... ADD [COLUMN] column_name type[(length)]. */
static int alter_table_add_column(S6Tok *t, int n)
{
    if (n < 6 || !ieq(t[0].text, "alter") ||
        !ieq(t[1].text, "table") || !ieq(t[3].text, "add"))
    {
        puts("Sprint 8 ALTER TABLE: use ALTER TABLE table ADD [COLUMN] column type.");
        return 1;
    }

    S6Table *tb = find_table(t[2].text);
    if (!tb)
    {
        printf("Sprint 8 ALTER TABLE: table not found: %s.\n", t[2].text);
        return 1;
    }

    int i = 4;
    if (i < n && ieq(t[i].text, "column")) i++;
    if (i + 1 >= n)
    {
        puts("Sprint 8 ALTER TABLE: missing column name or type.");
        return 1;
    }

    const char *column_name = t[i++].text;
    const char *type_name = t[i++].text;

    if (col_index(tb, column_name) >= 0)
    {
        printf("Sprint 8 ALTER TABLE: column already exists: %s.\n", column_name);
        return 1;
    }
    if (tb->column_count >= S6_MAX_COLUMNS)
    {
        puts("Sprint 8 ALTER TABLE: maximum 16 columns reached.");
        return 1;
    }
    if (strlen(column_name) >= S6_NAME || strlen(type_name) >= S6_TYPE)
    {
        puts("Sprint 8 ALTER TABLE: column name or type is too long.");
        return 1;
    }

    char full_type[S6_TYPE];
    copy_text(full_type, sizeof(full_type), type_name);

    /* Accept a type length written as VARCHAR(100) or VARCHAR ( 100 ). */
    if (i < n && strcmp(t[i].text, "(") == 0)
    {
        if (i + 2 >= n || strcmp(t[i + 2].text, ")") != 0 ||
            !numeric(t[i + 1].text, &(double){0}))
        {
            puts("Sprint 8 ALTER TABLE: expected a numeric type length, e.g. VARCHAR(100).");
            return 1;
        }
        if (strlen(full_type) + strlen(t[i + 1].text) + 3 >= sizeof(full_type))
        {
            puts("Sprint 8 ALTER TABLE: type declaration is too long.");
            return 1;
        }
        strcat(full_type, "(");
        strcat(full_type, t[i + 1].text);
        strcat(full_type, ")");
        i += 3;
    }

    if (i < n && strcmp(t[i].text, ";") == 0) i++;
    if (i != n)
    {
        puts("Sprint 8 ALTER TABLE: unexpected extra tokens.");
        return 1;
    }

    /* Add metadata only; existing rows keep their values and the new field is empty. */
    int old_count = tb->column_count;
    S6Column *new_column = &tb->columns[old_count];
    memset(new_column, 0, sizeof(*new_column));
    copy_text(new_column->name, sizeof(new_column->name), column_name);
    copy_text(new_column->type, sizeof(new_column->type), full_type);
    tb->column_count++;

    if (!save_schema())
    {
        tb->column_count = old_count;
        memset(new_column, 0, sizeof(*new_column));
        puts("Sprint 8 ALTER TABLE: failed to save schema; change was rolled back.");
        return 1;
    }

    printf("Sprint 8: column %s added to table %s.\n", column_name, tb->name);
    printf("Existing rows are preserved; the new column is empty for existing rows.\n");
    return 1;
}


/* Sprint 9-11 extension. Constraint/index metadata is kept in separate sidecars
   so the existing schema.dat and schema_rows.dat formats are not changed. */
#define S6_EXT_FILE "./data/schema_ext.dat"
#define S6_EXT_MAX 256
#define S6_EXT_PK 1u
typedef struct { uint32_t magic; int count; struct {int tid,col; unsigned flags;} rule[S6_EXT_MAX]; } S6Ext;
static S6Ext s6_ext;
static int s6_ext_loaded;
static int s6_ext_load(void)
{
    if (s6_ext_loaded)
        return 1;

    FILE *f = fopen(S6_EXT_FILE, "rb");
    if (f)
    {
        S6Ext x;
        int ok = fread(&x, sizeof(x), 1, f) == 1;
        fclose(f);
        if (!ok || x.magic != 0x58394558u ||
            x.count < 0 || x.count > S6_EXT_MAX)
            return 0;
        s6_ext = x;
    }
    else
    {
        memset(&s6_ext, 0, sizeof(s6_ext));
        s6_ext.magic = 0x58394558u;
    }

    s6_ext_loaded = 1;
    return 1;
}
static int s6_ext_save(void){FILE*f=fopen(S6_EXT_FILE,"wb");if(!f)return 0;int ok=fwrite(&s6_ext,sizeof(s6_ext),1,f)==1;fclose(f);return ok;}
static unsigned s6_flags(int tid,int col){for(int i=0;i<s6_ext.count;i++)if(s6_ext.rule[i].tid==tid&&s6_ext.rule[i].col==col)return s6_ext.rule[i].flags;return 0;}
static int s6_setflag(int tid,int col,unsigned flag){
 unsigned current=s6_flags(tid,col);
 if((current&flag)==flag){
  puts("Constraint already exists on this column.");
  return 0;
 }
 if(flag&S6_EXT_PK){
  for(int c=0;c<S6_MAX_COLUMNS;c++){
   if(c!=col&&(s6_flags(tid,c)&S6_EXT_PK)){
    puts("Constraint: table already has a PRIMARY KEY.");
    return 0;
   }
  }
 }
 for(int i=0;i<s6_ext.count;i++){
  if(s6_ext.rule[i].tid==tid&&s6_ext.rule[i].col==col){
   s6_ext.rule[i].flags|=flag;
   return s6_ext_save();
  }
 }
 if(s6_ext.count>=S6_EXT_MAX)return 0;
 int i=s6_ext.count++;
 s6_ext.rule[i].tid=tid;
 s6_ext.rule[i].col=col;
 s6_ext.rule[i].flags=flag;
 return s6_ext_save();
}

static int s6_index_compare(const void *pa, const void *pb)
{
    const S6IndexEntry *a = (const S6IndexEntry *)pa;
    const S6IndexEntry *b = (const S6IndexEntry *)pb;
    if (a->tid != b->tid) return a->tid < b->tid ? -1 : 1;
    if (a->col != b->col) return a->col < b->col ? -1 : 1;
    int c = cmpval(a->value, b->value);
    if (c != 0) return c;
    return a->row_no < b->row_no ? -1 : a->row_no > b->row_no ? 1 : 0;
}

/* Sprint 12: persist a sorted index for every column marked with index flag 8. */
static int s6_index_rebuild(void)
{
    S6IndexFile *file = (S6IndexFile *)calloc(1, sizeof(*file));
    if (!file) return 0;
    file->magic = S6_INDEX_MAGIC;
    for (int r = 0; r < rows.count; ++r)
    {
        S6Row *row = &rows.rows[r];
        S6Table *tb = NULL;
        for (int t = 0; t < schema.count; ++t)
            if (schema.tables[t].table_id == row->table_id) { tb = &schema.tables[t]; break; }
        if (!tb) continue;
        for (int c = 0; c < tb->column_count; ++c)
        {
            if (!(s6_flags(row->table_id, c) & 8u)) continue;
            if (file->count >= S6_INDEX_MAX) { free(file); return 0; }
            S6IndexEntry *e = &file->entries[file->count++];
            e->tid = row->table_id; e->col = c; e->row_no = r;
            copy_text(e->value, sizeof(e->value), row->values[c]);
        }
    }
    qsort(file->entries, (size_t)file->count, sizeof(file->entries[0]), s6_index_compare);
    FILE *f = fopen(S6_INDEX_FILE, "wb");
    if (!f) { free(file); return 0; }
    int ok = fwrite(file, sizeof(*file), 1, f) == 1;
    if (fclose(f) != 0) ok = 0;
    free(file);
    if (ok) s6_index_ready = 1;
    return ok;
}
static int s6_index_lookup(int tid, int col, const char *value, int *row_numbers, int capacity)
{
    S6IndexFile *file = (S6IndexFile *)malloc(sizeof(*file));
    if (!file) return -1;
    FILE *f = fopen(S6_INDEX_FILE, "rb");
    if (!f) { free(file); return -1; }
    int ok = fread(file, sizeof(*file), 1, f) == 1;
    fclose(f);
    if (!ok || file->magic != S6_INDEX_MAGIC || file->count < 0 ||
        file->count > S6_INDEX_MAX) { free(file); return -1; }

    int lo = 0, hi = file->count;
    while (lo < hi)
    {
        int mid = lo + (hi - lo) / 2;
        S6IndexEntry *e = &file->entries[mid];
        int c = e->tid != tid ? (e->tid < tid ? -1 : 1) :
                e->col != col ? (e->col < col ? -1 : 1) : cmpval(e->value, value);
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    int count = 0;
    for (int i = lo; i < file->count; ++i)
    {
        S6IndexEntry *e = &file->entries[i];
        if (e->tid != tid || e->col != col || cmpval(e->value, value) != 0) break;
        if (e->row_no >= 0 && e->row_no < rows.count && count < capacity)
            row_numbers[count++] = e->row_no;
    }
    free(file);
    return count;
}

static int s6_drop(S6Tok*t,int n){
 if(n<3||!ieq(t[0].text,"drop")||!ieq(t[1].text,"table"))return 0;
 S6Table*tb=find_table(t[2].text);if(!tb){printf("DROP TABLE: table not found: %s\n",t[2].text);return 1;}
 int tid=tb->table_id, pos=(int)(tb-schema.tables);
 for(int r=0;r<rows.count;){if(rows.rows[r].table_id==tid){memmove(&rows.rows[r],&rows.rows[r+1],(size_t)(rows.count-r-1)*sizeof(S6Row));rows.count--;}else r++;}
 memmove(&schema.tables[pos],&schema.tables[pos+1],(size_t)(schema.count-pos-1)*sizeof(S6Table));schema.count--;
 for(int k=0;k<s6_ext.count;){if(s6_ext.rule[k].tid==tid){memmove(&s6_ext.rule[k],&s6_ext.rule[k+1],(size_t)(s6_ext.count-k-1)*sizeof(s6_ext.rule[0]));s6_ext.count--;}else k++;}
 if(!save_schema()||!save_rows()||!s6_ext_save()){puts("DROP TABLE: failed to save changes.");return 1;}
 s6_index_ready = 0;
 if (!s6_index_rebuild()) puts("Warning: index rebuild failed after DROP TABLE.");
 printf("Table %s dropped. Schema-based rows were removed.\n",t[2].text);return 1;
}
static int s6_constraint(S6Tok*t,int n){
 if(n<5||!ieq(t[0].text,"alter")||!ieq(t[1].text,"table")||!ieq(t[3].text,"add"))return 0;
 S6Table*tb=find_table(t[2].text);if(!tb)return 0;
 int i=4;unsigned flag=0;
 if(ieq(t[i].text,"constraint")){if(i+2>=n)return 1;i+=2;}
 if(ieq(t[i].text,"primary")&&i+1<n&&ieq(t[i+1].text,"key")){flag=S6_EXT_PK|S6_EXT_NN|S6_EXT_UQ;i+=2;}
 else if(ieq(t[i].text,"not")&&i+1<n&&ieq(t[i+1].text,"null")){flag=S6_EXT_NN;i+=2;}
 else if(ieq(t[i].text,"unique")){flag=S6_EXT_UQ;i++;}
 else return 0;
 if(i<n&&strcmp(t[i].text,"(")==0)i++;
 if(i>=n){puts("Constraint: column name is required.");return 1;}
 int c=col_index(tb,t[i].text);
 if(c<0){printf("Constraint: unknown column %s.\n",t[i].text);return 1;}
 if(flag&S6_EXT_PK){
  for(int k=0;k<tb->column_count;k++)if(s6_flags(tb->table_id,k)&S6_EXT_PK){
   puts("Constraint: table already has a PRIMARY KEY.");return 1;
  }
 }
 unsigned current=s6_flags(tb->table_id,c);
 if((current&flag)==flag){printf("Constraint already exists on %s.%s.\n",tb->name,tb->columns[c].name);return 1;}
 for(int r=0;r<rows.count;r++)if(rows.rows[r].table_id==tb->table_id){
  if((flag&S6_EXT_NN)&&(!rows.rows[r].values[c][0]||ieq(rows.rows[r].values[c],"NULL"))){puts("Constraint: existing empty values prevent NOT NULL.");return 1;}
  if(flag&S6_EXT_UQ)for(int q=0;q<r;q++)if(rows.rows[q].table_id==tb->table_id&&!strcmp(rows.rows[q].values[c],rows.rows[r].values[c])){puts("Constraint: duplicate existing values prevent UNIQUE.");return 1;}
 }
 if(!s6_setflag(tb->table_id,c,flag))puts("Constraint: could not save rule.");
 else printf("Constraint added on %s.%s.\n",tb->name,tb->columns[c].name);
 return 1;
}
static int s6_index_stmt(S6Tok*t,int n){
 if(n<7||!ieq(t[0].text,"create")||!ieq(t[1].text,"index"))return 0;
 int on=-1;for(int i=3;i<n;i++)if(ieq(t[i].text,"on")){on=i;break;}
 if(on<0||on+2>=n){puts("CREATE INDEX idx ON table (column)");return 1;}
 S6Table*tb=find_table(t[on+1].text);if(!tb){puts("CREATE INDEX: table not found.");return 1;}
 int c=on+2;if(strcmp(t[c].text,"(")==0)c++;if(c>=n)return 1;
 int ci=col_index(tb,t[c].text);if(ci<0){puts("CREATE INDEX: unknown column.");return 1;}
 /* Register the indexed column and build its persistent sorted entries. */
 unsigned existing = s6_flags(tb->table_id, ci);
 if (!(existing & 8u) && !s6_setflag(tb->table_id,ci,8u))
 {
  puts("CREATE INDEX: failed to persist index.");
  return 1;
 }
 if (!s6_index_rebuild())
 {
  puts("CREATE INDEX: index build failed.");
  return 1;
 }
 printf("Index %s created on %s.%s; index file rebuilt.\n",
        t[2].text, tb->name, tb->columns[ci].name);
 return 1;
}
static int s6_tx_stmt(S6Tok*t,int n){
 if(ieq(t[0].text,"begin")||(ieq(t[0].text,"start")&&n>1&&ieq(t[1].text,"transaction"))){
  if(s6_tx_active){puts("Transaction already active.");return 1;}
  s6_tx_schema=schema;s6_tx_rows=rows;s6_tx_active=1;puts("Transaction started.");return 1;
 }
 if(ieq(t[0].text,"commit")){
  if(!s6_tx_active){puts("No active transaction.");return 1;}
  s6_tx_active=0;if(!save_schema()||!save_rows()){puts("COMMIT: disk save failed.");return 1;}
  s6_index_ready = 0;
  if (!s6_index_rebuild())
   puts("Warning: index rebuild failed after COMMIT.");
  puts("Transaction committed.");
  return 1;
 }
 if(ieq(t[0].text,"rollback")){
  if(!s6_tx_active){puts("No active transaction.");return 1;}
  schema=s6_tx_schema;rows=s6_tx_rows;s6_tx_active=0;
  if (!save_schema() || !save_rows()) puts("ROLLBACK: disk restore failed.");
  s6_index_ready = 0;
  if (!s6_index_rebuild()) puts("Warning: index rebuild failed after ROLLBACK.");
  puts("Transaction rolled back.");return 1;
 }
 return 0;
}

int sql6_execute(const char *sql)
{
    if (!sql) return 0;
    S6Tok t[256];
    int n = 0;
    if (!tokenize(sql, t, &n) || n == 0) return 0;
    if (!s6_ext_load()) { puts("Sprint 9: cannot load constraint metadata."); return 1; }
    if (!s6_index_ready) (void)s6_index_rebuild();
    if (s6_tx_stmt(t,n)) return 1;
    if (s6_drop(t,n)) return 1;
    if (s6_constraint(t,n)) return 1;
    if (s6_index_stmt(t,n)) return 1;

    /* Do not let incomplete CREATE TABLE statements fall through to the legacy
       table parser. Schema tables must always include column definitions. */
    if (ieq(t[0].text, "create") && n >= 2 && ieq(t[1].text, "table"))
        return create_table(t, n);
    if (ieq(t[0].text, "alter"))
        return alter_table_add_column(t, n);
    if (ieq(t[0].text, "insert"))
        return insert_row(t, n);
    if (ieq(t[0].text, "select"))
        return select_query(t, n);
    return 0;
}

