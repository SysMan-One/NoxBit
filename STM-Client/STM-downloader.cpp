#include "STM-defines.h"


int start_downloader(char* init_id)
{
PROC_INFO downloader;
std::list<char*> ids;
char content_id[ARR_MAX_SIZE], *tmp;
int bytes, status;
fd_set read_s;
struct timeval time_out;

    $LOG(STS$K_SUCCESS, "STM-Downloader : started with content_id \"%s\"", &downloader.content_id[0]);

    tmp = (char*)malloc(sizeof(strlen(init_id)));
    strcpy(tmp, init_id);
    ids.push_back(tmp);

    /*
    ** Save process information
    */
    downloader.pid = getpid();
    downloader.ppid = getppid();
    strcpy(&downloader.content_id[0], init_id);
    sprintf(&downloader.pipe_name[0], "/tmp/%s", TORRENT_NP_NAME);

    /*
    ** Open named pipe for get new content_id
    */
    if ( (downloader.fd = open(&downloader.pipe_name[0], O_RDONLY | O_NONBLOCK)) == -1 )
    {
        $LOG(STS$K_ERROR, "STM-Downloader : Cannot open Named pipe  \"%s\" : %s", &downloader.pipe_name[0], strerror(errno));
        return -1;
    }
    $LOG(STS$K_SUCCESS, "STM-Downloader : Named pipe \"%s\" is opened", &downloader.pipe_name[0]);


    /*
    ** Main sycle of downloading torrents
    */
    while ( !ids.empty() )
    {
        FD_ZERO(&read_s);
        FD_SET(downloader.fd, &read_s);
        time_out.tv_sec = 1; //one second for select;

        if ( (status = select(downloader.fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
        {
            if ( (bytes = read(downloader.fd, &content_id[0], ARR_MAX_SIZE)) == -1 )
            {
                $LOG(STS$K_ERROR, "STM-Downloader : Error while reading from Named pipe  \"%s\" : %s", &downloader.pipe_name[0], strerror(errno));
                close(downloader.fd);
                remove(&downloader.pipe_name[0]);
                return -1;
            }
            else if ( bytes )
            {
                $LOG(STS$K_SUCCESS, "STM-Downloader : Read %d bytes from Named pipe  \"%s\"", bytes, &downloader.pipe_name[0]);
                $LOG(STS$K_INFO, "STM-Downloader : Message from Named pipe  \"%s\" : %.*s", &downloader.pipe_name[0], bytes, &content_id[0]);

                //TODO parse message and add torrent
                tmp = (char*)malloc(sizeof(strlen(&downloader.content_id[0])));
                strcpy(tmp, &downloader.content_id[0]);
                ids.push_back(tmp);
            }
        }
        else if ( status == -1 )
        {
            $LOG(STS$K_ERROR, "STM-Downloader : Error while use 'select()' to Named pipe  \"%s\" : %s", &downloader.pipe_name[0], strerror(errno));
            close(downloader.fd);
            remove(&downloader.pipe_name[0]);
            return -1;
        }
    }

    //TODO Send signal to main process
    //kill(downloader.ppid, SIGUSR1);

    $LOG(STS$K_SUCCESS, "STM-Downloader : %s", "was stopped");

    return 0;
}
