#include "STM-defines.h"

int start_downloader(char *init_id)
{
std::list<char*> content_ids;
char *tmp, content_id[256];
int torrent_fd, received_bytes, status;
fd_set read_s;
struct timeval time_out;

    $LOG(STS$K_SUCCESS, "STM-Downloader : started with content_id \"%s\"", init_id);

    tmp = (char*)malloc(sizeof(strlen((char*)init_id)));
    strcpy(tmp, (char*)init_id);
    content_ids.push_back(tmp);

    time_out.tv_sec = 1; //one second for select;

    if ( (torrent_fd = open(NAMEDPIPE_NAME, O_RDONLY | O_NONBLOCK)) == -1 )
    {
        $LOG(STS$K_ERROR, "STM-Downloader : Cannot open Named pipe  \"%s\" : %s", NAMEDPIPE_NAME, strerror(errno));
        return -1;
    }
    $LOG(STS$K_SUCCESS, "STM-Downloader : Named pipe \"%s\" is opened", NAMEDPIPE_NAME);


    while ( 1 )
    {
        FD_ZERO(&read_s);
        FD_SET(torrent_fd, &read_s);

        if ( (status = select(torrent_fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
        {
            if ( (received_bytes = read(torrent_fd, &content_id[0], NAMEDPIPE_SIZE)) == -1 )
            {
                $LOG(STS$K_ERROR, "STM-Downloader : Error while reading from Named pipe  \"%s\" : %s", NAMEDPIPE_NAME, strerror(errno));
                continue;
                close(torrent_fd);
                remove(NAMEDPIPE_NAME);
                return -1;
            }
            else if ( received_bytes )
            {
                $LOG(STS$K_SUCCESS, "STM-Downloader : Read %d bytes from Named pipe  \"%s\"", received_bytes, NAMEDPIPE_NAME);
                $LOG(STS$K_INFO, "STM-Downloader : Message from Named pipe  \"%s\" : %.*s", NAMEDPIPE_NAME, received_bytes, &content_id[0]);
            }
        }
        else if ( status == -1 )
        {
            $LOG(STS$K_ERROR, "STM-Downloader : Error while use 'select()' to Named pipe  \"%s\" : %s", NAMEDPIPE_NAME, strerror(errno));
            close(torrent_fd);
            remove(NAMEDPIPE_NAME);
            return -1;
        }
        else
          $LOG(STS$K_SUCCESS, "STM-Downloader : Nothing to read from Named pipe  \"%s\"", NAMEDPIPE_NAME);

        //TODO PARSE MESSAGE FROM NAMED PIPE

        //ADD TO SESSION OR EXIT PROCESS

    }

    $LOG(STS$K_SUCCESS, "STM-Downloader : %s", "was stopped");

    return 0;
}
