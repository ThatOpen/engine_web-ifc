/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
 
#pragma once
 
#include <vector>
#include <istream>
#include <iostream>
#include <functional>
#include <string>
#include <string_view>
#include <cstring>
#include <cstdint>
#include <algorithm>
 
namespace webifc::parsing
{
  
  enum IfcTokenType : char
  {
    UNKNOWN = 0,
    STRING,
    LABEL,
    ENUM,
    REAL,
    REF,
    EMPTY,
    SET_BEGIN,
    SET_END,
    LINE_END,
    INTEGER,
    BINARY
  };

  // Length prefix of a BINARY token. Embedded STEP binary literals (e.g. textures) can exceed 65535 characters.
  using BinaryLength = uint32_t;

  // Receives a line of the source: its express ID (0 if it has none), its first label, and its range in bytes,
  // from its first reference or label up to and including the closing ';'. The references are those in its arguments,
  // in order.
  using LineCallback = std::function<void(uint32_t expressID, std::string_view label, size_t offset, size_t length, const std::vector<uint32_t> &references)>;

  struct LineScan
  {
    // what is left after this many bytes belongs to a line, string or comment that has not ended
    size_t consumed = 0;
    // the part ends inside a string, binary value, enumeration value or comment
    bool unterminated = false;
    // the part has a value that is not valid, whatever follows it
    bool malformed = false;
    // it is malformed because of an express ID, or a reference to one, that does not fit 32 bits
    bool idTooLarge = false;
  };

  // Rounding of token chunk sizes fitted to a small source, and the read size of the line counting pass
  constexpr size_t CHUNK_ROUNDING = 1 << 20;
  constexpr size_t COUNT_BUFFER_SIZE = 1 << 20;


  class IfcTokenStream 
  {
      public:
        IfcTokenStream(const size_t chunkSize, const uint64_t maxChunks);
        ~IfcTokenStream();
        bool SetTokenSource(const std::function<uint32_t(char *, size_t, size_t)> &requestData, bool fromStream = false);
        bool SetTokenSource(std::istream &requestData);
        // Finds the lines in a part of a source that starts between two lines. It may end anywhere: the next part
        // has to start at `consumed`.
        static LineScan ScanLines(const std::string_view part, const size_t chunkSize, const LineCallback &onLine);
        template <typename T> T Read()
        {
          if (!_cChunk->IsLoaded()) {
            checkMemory();
            _activeChunks++;
          }
          T v =  _cChunk->Read<T>(_readPtr);
          Forward(sizeof(T));
          return v;
        }
        template <typename T> void Push(T input)
        {
          Push(&input,sizeof(T));
        }
        void Push(void *v, const size_t size);
        std::string_view ReadString();
        std::string_view ReadBinaryString();
        // Length prefix of a variable-length token: 32-bit for BINARY, 16-bit for all other types.
        inline size_t ReadLength(IfcTokenType t) { return t == IfcTokenType::BINARY ? Read<BinaryLength>() : Read<uint16_t>(); }
        void MoveTo(const size_t pos);
        size_t GetReadOffset();
        size_t GetTotalSize();
        IfcTokenStream * Clone();
        size_t GetNoLines();


        inline void Forward(const size_t size)
        {
          _readPtr+=size;
          while (_readPtr >= _cChunk->TokenSize()) 
          {
            if (_currentChunk == _chunks.size()-1)
            {
              _readPtr = _chunks.back().TokenSize();
              return;
            }
            _readPtr -= _cChunk->TokenSize();
            _currentChunk++;
            _cChunk = &_chunks[_currentChunk];
          }
        }

        inline void Back()
        {
          if (_readPtr == 0 ) 
          {
            if (_currentChunk > 0) 
            {
              _cChunk = &_chunks[--_currentChunk];
              _readPtr=_cChunk->TokenSize()-1;
              return;
            }
          }
          _readPtr--;
        }

        inline bool IsAtEnd()
        {
          return _currentChunk >= _chunks.size()-1 && _readPtr >= _chunks.back().TokenSize();
        }

      private:
        void checkMemory();
        size_t _readPtr = 0;
      	size_t _currentChunk = 0;
        size_t _activeChunks = 0;
        size_t _chunkSize;
        uint64_t _maxChunks;
        class IfcFileStream
        {
          public:
            IfcFileStream(const std::function<uint32_t(char *, size_t, size_t)> &requestData, const uint32_t size, bool fromStream);
            ~IfcFileStream();
            void Go(const uint32_t ref);
            void Back();
            char Next();
            void Clear();
            IfcFileStream * Clone();

            inline void Forward() 
            {
              if (IsAtEnd()) return;
              _pointer++;
              if (_pointer == _currentSize && _currentSize != 0)
              {
                _startRef += _currentSize;
                load();
              }
            }

            inline char Prev() { return _pointer == 0 ? prev : _buffer[_pointer-1]; }
            inline bool IsAtEnd() { return _pointer == _currentSize && _currentSize == 0; }
            inline size_t GetRef() { return _startRef + _pointer; }
            inline char Get() { return _pointer < _currentSize ? _buffer[_pointer] : 0; }
            inline size_t GetNoLines() { return noLines; }
            // Size of the source in bytes, measured while counting lines; 0 when unknown (stream sources)
            inline size_t GetFileSize() { return fileSize; }

          private:
            void load();
            std::function<uint32_t(char *, size_t, size_t)> _dataSource;
            size_t _pointer=0;
            size_t _size;
            char prev = 0;
            size_t _currentSize=0;
            size_t _startRef=0;
            char * _buffer;
            size_t noLines=0;
            size_t fileSize=0;
            bool _fromStream;
        };
        // Follows the tokens of a source to find its lines, by the rules of IfcLoader::ParseLines
        class LineTracker
        {
            public:
              LineTracker(const LineCallback &onLine) : _onLine(onLine) {}
              void Ref(const uint32_t ref, const size_t offset)
              {
                Start(offset);
                if (_expressID == 0) _expressID = ref;
                else if (!_label.empty()) _references.push_back(ref);
              }
              void Label(const std::string_view label, const size_t offset)
              {
                Start(offset);
                if (_label.empty()) _label = label;
              }
              void End(const size_t offset)
              {
                if (!_label.empty())
                {
                  _onLine(_expressID, _label, _start, offset - _start, _references);
                  _references.clear();
                  _expressID = 0;
                  _label.clear();
                  _started = false;
                  _end = offset;
                }
              }
              // An express ID or a reference that does not fit 32 bits
              void IdTooLarge() { _idTooLarge = true; }
              bool HasIdTooLarge() const { return _idTooLarge; }
              // Whether a line has started that has not ended
              bool IsInLine() const { return _started; }
              // End of the last line
              size_t GetEnd() const { return _end; }
            private:
              void Start(const size_t offset)
              {
                if (!_started) _start = offset;
                _started = true;
              }
              const LineCallback &_onLine;
              uint32_t _expressID = 0;
              std::string _label;
              std::vector<uint32_t> _references;
              size_t _start = 0;
              size_t _end = 0;
              bool _started = false;
              bool _idTooLarge = false;
        };
        class IfcTokenChunk
        {
            public:
            	IfcTokenChunk(const size_t chunkSize, const size_t startRef, const size_t fileStartRef, IfcTokenStream::IfcFileStream *_fileStream, LineTracker *lineTracker = nullptr);
              bool Clear(bool force);
              bool Clear();
              std::string_view ReadString(const size_t ptr,const size_t size);
              inline bool IsLoaded() { return _loaded; }
              inline bool HasParseError() const { return _parseFailed; }
              inline size_t TokenSize() { return _currentSize; }
              inline size_t GetTokenRef() { return _startRef; }
              inline size_t GetMaxSize() { return _chunkSize; }
              
              inline void Push(void *v, const size_t size)
              {
                if (_chunkData == nullptr) _chunkData =  new uint8_t[_chunkSize];
                _currentSize+=size;
                if (_currentSize > _chunkSize) {
                    uint8_t * tmp = _chunkData;
                    _chunkData = new uint8_t[_currentSize];
                    std::memcpy(_chunkData, tmp, _currentSize-size);
                    _chunkSize = _currentSize;
                    delete[] tmp;
                }
                std::memcpy(_chunkData + _currentSize - size, v, size);
              }

              template <typename T> T Read(const size_t ptr)
              {
                if (!_loaded) Load();
                T v;
                std::memcpy(&v, _chunkData+ptr, sizeof(T));
                return v;
              }

              template <typename T> void Push(T input)
              {
                Push(&input,sizeof(T));
              }
            private:
              void Load();
              void Fail(const char *message);
              bool _loaded=false;
              bool _parseFailed=false;
              size_t _currentSize=0;
              size_t _startRef=0;
              size_t _fileStartRef;
              size_t _chunkSize;
            	uint8_t *_chunkData;
              IfcFileStream *_fileStream;
              LineTracker *_lineTracker;
        };
        IfcTokenStream(size_t activeChunks, uint64_t maxChunks, std::vector<IfcTokenChunk> &chunks,IfcFileStream * fileStream);
        std::vector<IfcTokenChunk> _chunks;
        IfcTokenChunk * _cChunk;
        IfcFileStream * _fileStream;
  };
  
}