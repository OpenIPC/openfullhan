#ifndef _FYMEDIA_BASE_H_
#define _FYMEDIA_BASE_H_

#include "fymedia.h"

int    fymedia_bus_init(void);
void   fymedia_bus_exit(void);


int fymedia_device_register(struct fymedia_device *pdev);

void fymedia_device_unregister(struct fymedia_device *pdev);


struct fymedia_driver *fymedia_driver_register(const char *name,
        struct module *owner,  struct fymedia_ops *ops);

void fymedia_driver_unregister(struct fymedia_driver *pdrv);

#endif
