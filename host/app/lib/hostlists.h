// T389 3.2: the lists of the host application, GET /v1/list/<name> (svc.h SvcList). menu, media and files are read on the task that asks; the others read models that belong to the UI task
// and are made there (hostapi_web_read, HWR_LIST).
#ifndef HOST_HOSTLISTS_H
#define HOST_HOSTLISTS_H

void hostlists_init(void);
// On the UI task: `q` is "<name>|<from>|<query>". The body's length, -1: no room.
int hostlists_now(const char *q, char *out, int cap, int *status);

#endif
