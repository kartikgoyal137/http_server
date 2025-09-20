#include <iostream>
#include <cstdlib>
#include <string>
#include <cstring>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sstream> 
#include <fstream>
#include <unordered_map>
#include <algorithm>
#include <thread>
#include <vector>
#include <zlib.h>
#include <set>

#include <cctype>

void to_lower(std::string& s) {
      std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c){ return std::tolower(c); });
}

std::string gzip_compress(const std::string &input) {
    z_stream zs{};
    deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY);

    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    zs.avail_in = input.size();

    std::string outstring;
    char outbuffer[32768];

    int ret;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(outbuffer);
        zs.avail_out = sizeof(outbuffer);

        ret = deflate(&zs, Z_FINISH);
        if (outstring.size() < zs.total_out) {
            outstring.append(outbuffer, zs.total_out - outstring.size());
        }
    } while (ret == Z_OK);

    deflateEnd(&zs);

    if (ret != Z_STREAM_END) {
        throw std::runtime_error("Gzip compression failed");
    }

    return outstring;
}

struct HttpRequest {
    std::string method;
    std::string path;
    std::string version;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

HttpRequest parse_request(const std::string& raw_request) {
    HttpRequest req;

    size_t pos = 0;
    size_t line_end = raw_request.find("\r\n");
    std::string request_line = raw_request.substr(0, line_end);

    std::istringstream rl(request_line);
    rl >> req.method >> req.path >> req.version;

    pos = line_end + 2; 
    while (true) {
        line_end = raw_request.find("\r\n", pos);
        if (line_end == std::string::npos || line_end == pos) {
            break;
        }

        std::string header_line = raw_request.substr(pos, line_end - pos);

        size_t colon = header_line.find(":");
        if (colon != std::string::npos) {
            std::string key = header_line.substr(0, colon);
            std::string value = header_line.substr(colon + 1);

            if (!value.empty() && value[0] == ' ')
                value.erase(0, 1);
            to_lower(key);
            req.headers[key] = value;
        }

        pos = line_end + 2;

    }

    size_t headers_end = raw_request.find("\r\n\r\n");
    if(headers_end!=std::string::npos) {
      size_t body_start = headers_end+4;
      req.body = raw_request.substr(body_start);
    }

    return req;
}

void handle_client(int client_socket, std::string base_directory) {
  while(true) {
        char buffer[4096] = {0};
        std::string response = "";

        int bytes_received = recv(client_socket, buffer, sizeof(buffer)-1, 0);
        if(bytes_received==0) {
          std::cout << "Client disconnected\n";
          close(client_socket);
          break;
        }
        else if(bytes_received<0) {
          std::cerr << "recv() error\n";
          close(client_socket);
          break;
        }
        else if(bytes_received>0) {
          buffer[bytes_received] = '\0';
          std::string request(buffer);

          HttpRequest parsed_request = parse_request(request);
          size_t path_1_idx =   parsed_request.path.find("/", 1);
          std::string path_1;
          if (path_1_idx != std::string::npos) {
              path_1 = parsed_request.path.substr(1, path_1_idx-1);
          } else {
              path_1 = parsed_request.path.substr(1);
          }
          
          std::string response_line;
          if(parsed_request.method=="GET") response_line = "HTTP/1.1 200 OK\r\n";
          else if(parsed_request.method=="POST") response_line = "HTTP/1.1 201 Created\r\n";
          
          std::vector<std::string> response_headers;
          std::set<std::string> st;
          bool gzip = false;
          response_headers.push_back("Content-Type: text/plain\r\n"); 
          if(parsed_request.headers.find("accept-encoding")!=parsed_request.headers.end()) {
            std::string encodings = parsed_request.headers["accept-encoding"];
            size_t pos = 0; 
            size_t start = 0;
            
            while(pos<encodings.size()) {
              pos = encodings.find(", ", start);
              st.insert(encodings.substr(start, pos-start));
              start = pos+2;
            }
            if(st.find("gzip")!=st.end()) {
                response_headers.push_back("content-encoding: gzip\r\n");
                gzip = true;
            }
          }
          std::string response_body = "";
          std::string len_body = "";

          std::ifstream file;
          
          if(path_1=="files") {
            response_headers[0] = "Content-Type: application/octet-stream\r\n"; 
            std::string file_path = base_directory+parsed_request.path.substr(path_1_idx+1);
            if(parsed_request.method=="GET")
            {
              file.open(file_path);
              if(file) {
                  std::stringstream file_buffer;
                  file_buffer << file.rdbuf();
                  std::string content = file_buffer.str();
                  response_body = content;
                  len_body = std::to_string(response_body.size());
              }

            }  
            else if(parsed_request.method=="POST") {
              std::ofstream writefile(file_path);
              if(writefile) {
                  writefile << parsed_request.body;
                  writefile.close();
              }
              response_body = parsed_request.body;
              len_body = parsed_request.headers["content-length"];
            }          
          }
          else if(path_1=="user-agent") {
            response_body = parsed_request.headers[path_1];
            len_body = std::to_string(response_body.size());
          }
          else if(path_1=="echo") {
            response_body = parsed_request.path.substr(path_1_idx+1);
            len_body = std::to_string(response_body.size());
          }
          
          if(gzip && parsed_request.method == "GET") {
            response_body = gzip_compress(response_body);
            len_body = std::to_string(response_body.size());
          }
          
          response_headers.push_back("Content-Length: "+len_body+"\r\n");

          response = response_line;
          for(auto& i : response_headers) response += i;
          response += "\r\n"+response_body;

          if(path_1=="files" && !file) {
                response = "HTTP/1.1 404 Not Found\r\n\r\n";
            }
          
          if(parsed_request.path == "/") response = "HTTP/1.1 200 OK\r\n\r\n";
          else if(path_1!="echo" && path_1!="user-agent" && path_1!="files") response = "HTTP/1.1 404 Not Found\r\n\r\n";

          if(parsed_request.headers["connection"]=="close") {
            response = response_line;
            response_headers.push_back("Connection: close\r\n");
            for(auto& i : response_headers) response += i;
            response += "\r\n"+response_body;
            send(client_socket, response.c_str(), response.size(), 0);
            close(client_socket);
            std::cout << "Client disconnected\n";
            break;
          }
        }

        send(client_socket, response.c_str(), response.size(), 0);

      }
}


int main(int argc, char **argv) {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  
  
  std::cout << "Logs from your program will appear here!\n";

  
  int server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) {
   std::cerr << "Failed to create server socket\n";
   return 1;
  }
  
  int reuse = 1;
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
    std::cerr << "setsockopt failed\n";
    return 1;
  }
  
  struct sockaddr_in server_addr;
  server_addr.sin_family = AF_INET;
  server_addr.sin_addr.s_addr = INADDR_ANY;
  server_addr.sin_port = htons(4221);
  
  if (bind(server_fd, (struct sockaddr *) &server_addr, sizeof(server_addr)) != 0) {
    std::cerr << "Failed to bind to port 4221\n";
    return 1;
  }
  
  int connection_backlog = 5;
  if (listen(server_fd, connection_backlog) != 0) {
    std::cerr << "listen failed\n";
    return 1;
  }
  
  struct sockaddr_in client_addr;
  int client_addr_len = sizeof(client_addr);
  
  std::cout << "Waiting for a client to connect...\n";

  std::string base_directory = ".";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--directory" && i + 1 < argc) {
            base_directory = argv[i + 1];
            ++i; 
        }
    }
  
  while(true) {
        int client_socket = accept(server_fd, (struct sockaddr *) &client_addr, (socklen_t *) &client_addr_len);
        if(client_socket<0) {
          std::cerr << "Failed to accept connection \n";
          continue;
        }
        
        std::cout << "Client connected\n";

        std::thread t(handle_client, client_socket, base_directory);
        t.detach();
        
  }
  
  
  close(server_fd);

  return 0;
}
