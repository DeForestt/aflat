
shared class Time {
    public adr amount;
};

shared class TimeSpec{
    long tv_sec;
    long tv_nsec;
};

shared class Times{
    public int tms_utime;
    public int tms_stime;
    public int tms_cutime;
    public int tms_cstime;
};

Times newTimes();

shared class Block{
    public int size; 
    public int free;
    public adr next;
};

shared class Bit{
	mutable int value;
	mutable adr last;
	mutable adr next;
};

Bit newBit(int value);

int af_free(object ptr);
int af_live_blocks();
long af_live_bytes();
long af_total_allocations();
int blockSize(object ptr);
Time newTime(object size);
adr af_malloc(usize size);
adr af_realloc(object ptr, usize size);
int inspectHeap();
int af_memcpy(object dst, immutable object src, usize size);
int panic(object msg);
int assert(bool cond, * object message);
int sleep(int seconds, * int nanoseconds);
adr _fCstr(object fmt, * object args);
adr _fString(object fmt, * object args);
adr _fUCstr(object fmt, * object args);
adr mmap(object addr, int len, int prot, int flags, int fd, int offset);
adr create(const int size, ? const any value);
void _fEachOr(const object iterator, const adr callback, *const any args);
adr _toOption(const any value);
int af_cpu_operation_begin(adr function, adr disposer, any arg1, any arg2, any arg3, adr output);
void af_cpu_operation_take_result(adr operation, adr &output);
