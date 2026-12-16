/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
 
 #include "IfcTokenStream.h"

 namespace webifc::parsing {

   IfcTokenStream::IfcFileStream::IfcFileStream(const std::function<uint32_t(char *, size_t, size_t)> &requestData, uint32_t size, bool fromStream) : _dataSource(requestData), _size(size), _fromStream(fromStream)
   {
      if (!fromStream) {
        // The counting pass reads the source in pieces of at most COUNT_BUFFER_SIZE, and measures its size.
        const size_t countBufferSize = std::min<size_t>(_size, COUNT_BUFFER_SIZE);
        char * countBuffer = new char[countBufferSize];
        size_t countSize = 0;
        size_t startCountRef =0;
        while ((countSize = _dataSource(countBuffer, startCountRef, countBufferSize)) != 0) {
          for (size_t i=0; i < countSize;i++) if (countBuffer[i]=='\n') noLines++;
            startCountRef+=countSize;
        }
        delete[] countBuffer;
        fileSize = startCountRef;
        // No need for a read buffer larger than the whole source
        if (fileSize > 0 && fileSize < _size) _size = fileSize;
      }
      _buffer = nullptr;
      load();
   }

   IfcTokenStream::IfcFileStream::~IfcFileStream() 
   {
    if (_buffer != nullptr) {
      delete[] _buffer;
      _buffer = nullptr;
    }
   }
   
   void IfcTokenStream::IfcFileStream::load()
   {
     if (_buffer == nullptr) _buffer = new char[_size];
     else if (_currentSize > 0) prev=_buffer[_currentSize-1];
     _currentSize = _dataSource(_buffer, _startRef, _size);
     _pointer = 0;
   }
       
   void IfcTokenStream::IfcFileStream::Go(uint32_t ref)
   {
      _startRef=ref;
      load();
   }

   void IfcTokenStream::IfcFileStream::Back()
   {
      if (_pointer == 0)
      {
        if (_startRef > 0) {
          _startRef--;
          load();
          _pointer = 0;
        }
      } 
      else
      {
        _pointer--;
      }
   } 

   void IfcTokenStream::IfcFileStream::Clear() 
   {
      delete[] _buffer;
      _buffer=nullptr;
   }

   IfcTokenStream::IfcFileStream* IfcTokenStream::IfcFileStream::Clone() {
    IfcFileStream * newStream = new IfcFileStream(_dataSource,_size,_fromStream);
    return newStream;
   }
 }