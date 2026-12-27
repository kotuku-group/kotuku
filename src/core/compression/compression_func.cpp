
template<class T> void wrb(T Value, APTR Target) {
   T encoded = Value;
   if constexpr (std::endian::native != std::endian::little) {
      if constexpr (sizeof(T) IS 2) encoded = __builtin_bswap16(Value);
      else encoded = __builtin_bswap32(Value);
   }
   copymem(&encoded, Target, sizeof(encoded));
}

//*********************************************************************************************************************

static ERR zip_entry_end(objFile *File, const ZipFile &Entry, uint32_t &End)
{
   auto error = acSeekStart(File, int64_t(Entry.Offset) + HEAD_NAMELEN);
   if (error != ERR::Okay) return error;

   uint8_t lengths[4];
   int count;
   error = acRead(File, std::span((int8_t *)lengths, sizeof(lengths)), &count);
   if (error != ERR::Okay) return error;
   if (count != sizeof(lengths)) return ERR::Read;

   auto name_length = lengths[0] | (lengths[1] << 8);
   auto extra_length = lengths[2] | (lengths[3] << 8);
   auto end = uint64_t(Entry.Offset) + HEAD_LENGTH + name_length + extra_length + Entry.CompressedSize;
   if (end > std::numeric_limits<uint32_t>::max()) return ERR::OutOfRange;
   End = uint32_t(end);
   return ERR::Okay;
}

//********************************************************************************************************************

static uint32_t zip_timestamp(objFile *File)
{
   DateTime *date;
   if (File->getDate(date) != ERR::Okay) return 0;
   if (date->Year < 1980) return 0x00210000;
   return (uint32_t(date->Year - 1980) << 25) | (date->Month << 21) | (date->Day << 16) |
      (date->Hour << 11) | (date->Minute << 5) | (date->Second >> 1);
}

//********************************************************************************************************************

static ERR write_zip_data(objFile *File, std::span<const int8_t> Data)
{
   if (Data.empty()) return ERR::Okay; // Archived names can be empty, but File rejects zero-length writes.

   int written;
   if (auto error = acWrite(File, Data, &written); error != ERR::Okay) return error;
   return (written IS int(Data.size())) ? ERR::Okay : ERR::Write;
}

//********************************************************************************************************************

static ERR write_zip_header(objFile *File, const ZipFile &Entry)
{
   if (auto error = acSeekStart(File, Entry.Offset); error != ERR::Okay) return error;

   uint8_t header[HEAD_LENGTH];
   copymem(glHeader, header, sizeof(header));
   wrb<uint16_t>(Entry.DeflateMethod, header + HEAD_DEFLATEMETHOD);
   wrb<uint32_t>(Entry.Timestamp, header + HEAD_TIMESTAMP);
   wrb<uint32_t>(Entry.CRC, header + HEAD_CRC);
   wrb<uint32_t>(Entry.CompressedSize, header + HEAD_COMPRESSEDSIZE);
   wrb<uint32_t>(Entry.OriginalSize, header + HEAD_FILESIZE);
   wrb<uint16_t>(Entry.Name.size(), header + HEAD_NAMELEN);
   auto data = std::span((const int8_t *)header, HEAD_LENGTH);
   if (auto error = write_zip_data(File, data); error != ERR::Okay) return error;
   return write_zip_data(File, std::span((const int8_t *)Entry.Name.data(), Entry.Name.size()));
}

//********************************************************************************************************************

static ERR write_zip_directory(objFile *, const std::list<ZipFile> &);

static ERR copy_zip_range(extCompression *Self, objFile *Source, objFile *Output, int64_t Start, int64_t End)
{
   if (Start IS End) return ERR::Okay;
   auto error = acSeekStart(Source, Start);
   if (error != ERR::Okay) return error;

   for (auto remaining = End - Start; remaining;) {
      auto length = std::min<int64_t>(remaining, SIZE_COMPRESSION_BUFFER);
      auto data = std::span((int8_t *)Self->Input.data(), length);
      int count;
      if ((error = acRead(Source, data, &count)) != ERR::Okay) return error;
      if (count != int(length)) return ERR::Read;
      if ((error = write_zip_data(Output, data)) != ERR::Okay) return error;
      remaining -= length;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Stage the replacement entry and back up the affected suffix in a private temporary file.  Update the original
// file in place so its hard links and metadata still refer to the same file.

struct ZipRewrite {
   struct Removal {
      std::list<ZipFile>::iterator Entry;
      uint32_t End;
   };

   extFile *Output = nullptr;
   std::list<ZipFile> Files;
   std::vector<Removal> Removed;
   std::string Path;
   uint32_t DataEnd = 0;
   uint32_t RemovedBytes = 0;

   ZipRewrite() = default;
   ZipRewrite(const ZipRewrite &) = delete;
   ZipRewrite & operator=(const ZipRewrite &) = delete;

   ~ZipRewrite() {
      if (Output) FreeResource(Output);
      if (not Path.empty()) DeleteFile(Path, nullptr);
   }

   template <class Predicate> ERR prepare(extCompression *Self, Predicate Remove) {
      if ((Self->FileIO->Flags & FL::VIRTUAL) != FL::NIL) return ERR::NoSupport;
      if ((Self->FileIO->Flags & FL::WRITE) IS FL::NIL) return ERR::NoPermission;

      auto error = zip_entry_end(Self->FileIO, Self->Files.back(), DataEnd);
      if (error != ERR::Okay) return error;

      uint32_t cursor = 0;
      for (auto entry = Self->Files.begin(); entry != Self->Files.end(); ++entry) {
         if (entry->Offset < cursor) return ERR::Read;
         if (Remove(*entry)) {
            uint32_t end;
            if ((error = zip_entry_end(Self->FileIO, *entry, end)) != ERR::Okay) return error;
            if (end > DataEnd) return ERR::Read;
            cursor = end;
            RemovedBytes += end - entry->Offset;
            Removed.push_back({ entry, end });
         }
         else Files.emplace_back(*entry).Offset -= RemovedBytes;
      }

      auto temp_path = "temp:.kotuku-zip-" + std::to_string(PreciseTime()) + "-" +
         std::to_string(GetThreadID()) + ".tmp";
      extFile::create output = {
         fl::Path(temp_path), fl::Flags(FL::NEW|FL::EXCLUSIVE|FL::READ|FL::WRITE),
         fl::Permissions(PERMIT::USER_READ|PERMIT::USER_WRITE)
      };
      if (not output.ok()) return output.error;
      Path = std::move(temp_path);
      Output = output.detach();
#ifdef __unix__
      // Global File defaults can override the requested creation permissions.
      if (fchmod(Output->Handle, S_IRUSR|S_IWUSR) IS -1) return convert_errno(errno, ERR::NoPermission);
#endif
      return ERR::Okay;
   }

   ERR write_update(extCompression *Self, uint32_t BackupStart, uint32_t ReplacementSize) {
      auto file = Self->FileIO;
      auto cursor = Removed.front().Entry->Offset;
      auto error = acSeekStart(file, cursor);
      if (error != ERR::Okay) return error;

      auto copy_retained = [&](uint32_t End) {
         auto start = int64_t(ReplacementSize) + (cursor - BackupStart);
         return copy_zip_range(Self, Output, file, start, start + (End - cursor));
      };

      for (const auto &removal : Removed) {
         if ((error = copy_retained(removal.Entry->Offset)) != ERR::Okay) return error;
         cursor = removal.End;
      }
      if ((error = copy_retained(DataEnd)) != ERR::Okay) return error;
      if ((error = copy_zip_range(Self, Output, file, 0, ReplacementSize)) != ERR::Okay) return error;
      if ((error = write_zip_directory(file, Files)) != ERR::Okay) return error;

      // Keep the original extent available for rollback until the updated directory has been flushed.
      if ((error = file->flush()) != ERR::Okay) return error;
      return file->setSize(file->Position);
   }

   ERR publish(extCompression *Self, ZipFile *Replacement = nullptr) {
      auto file = Self->FileIO;
      uint32_t backup_start = Removed.front().Entry->Offset;
      uint32_t replacement_size = 0;
      if (Replacement) {
         if (auto error = zip_entry_end(Output, *Replacement, replacement_size); error != ERR::Okay) return error;
         Replacement->Offset = DataEnd - RemovedBytes;
         if (uint64_t(Replacement->Offset) + replacement_size > std::numeric_limits<uint32_t>::max()) {
            return ERR::OutOfRange;
         }
         Files.push_back(std::move(*Replacement));
      }
      else if (Files.empty()) {
         // Truncation alone can remove every entry without overwriting any data first.
         if (auto error = file->setSize(0); error != ERR::Okay) return error;
         Self->Files.clear();
         Self->ArchiveModified = false;
         return ERR::Okay;
      }
      else if (Files.back().Offset < backup_start) {
         // A trailing deletion can put the directory before the first removed entry if there is padding.
         uint32_t end;
         if (auto error = zip_entry_end(file, Files.back(), end); error != ERR::Okay) return error;
         backup_start = std::min(backup_start, end);
      }

      int64_t original_size;
      auto error = file->getSize(original_size);
      if (error != ERR::Okay) return error;
      if (original_size < DataEnd) return ERR::Read;
      if ((error = acSeekStart(Output, replacement_size)) != ERR::Okay) return error;
      if ((error = copy_zip_range(Self, file, Output, backup_start, original_size)) != ERR::Okay) return error;
      if ((error = Output->flush()) != ERR::Okay) return error;

      if ((error = write_update(Self, backup_start, replacement_size)) != ERR::Okay) {
         auto restore = acSeekStart(file, backup_start);
         if (restore IS ERR::Okay) {
            auto backup_end = replacement_size + (original_size - backup_start);
            restore = copy_zip_range(Self, Output, file, replacement_size, backup_end);
         }
         if (restore IS ERR::Okay) restore = file->setSize(original_size);
         if (restore IS ERR::Okay) restore = file->flush();
         if (restore != ERR::Okay) kt::Log(__FUNCTION__).warning("ZIP rollback failed: %s", GetErrorMsg(restore));
         return error;
      }

      for (const auto &removal : Removed) Self->Files.erase(removal.Entry);
      auto updated = Files.begin();
      for (auto &entry : Self->Files) entry.Offset = (updated++)->Offset;
      Self->Files.splice(Self->Files.end(), Files, updated, Files.end());
      Self->ArchiveModified = false;
      return ERR::Okay;
   }
};

//********************************************************************************************************************

static ERR start_zip_entry(extCompression *Self, const std::string &Name, ZipRewrite &Rewrite, uint32_t &Offset)
{
   for (const auto &entry : Self->Files) {
      if (not iequals(entry.Name, Name)) continue;
      auto remove = [&entry](const ZipFile &Candidate) { return &Candidate IS &entry; };
      Offset = 0;
      return Rewrite.prepare(Self, remove);
   }
   return Self->Files.empty() ? ERR::Okay : zip_entry_end(Self->FileIO, Self->Files.back(), Offset);
}

//********************************************************************************************************************

static ERR commit_zip_entry(extCompression *Self, ZipRewrite &Rewrite, ZipFile &Entry)
{
   if (Rewrite.Output) {
      if (auto error = write_zip_header(Rewrite.Output, Entry); error != ERR::Okay) return error;
      return Rewrite.publish(Self, &Entry);
   }

   Self->ArchiveModified = true;
   if (auto error = write_zip_header(Self->FileIO, Entry); error != ERR::Okay) return error;
   if (auto error = Self->FileIO->flush(); error != ERR::Okay) return error;
   Self->Files.push_back(std::move(Entry));
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR compression_feedback(extCompression *Self, CompressionFeedback &Feedback)
{
   switch (send_feedback(Self, &Feedback)) {
      case ERR::Terminate:
      case ERR::Cancelled: return ERR::Cancelled;
      case ERR::Skip:      return ERR::Skip;
      default:             return ERR::Okay;
   }
}

//********************************************************************************************************************

static void print(extCompression *Self, std::string_view Buffer)
{
   kt::Log log;
   if (Self->OutputID) {
      kt::ScopedObjectLock output(Self->OutputID);
      if (output.granted()) acDataFeed(*output, Self, DATA::TEXT,
         std::span<const int8_t>((const int8_t *)Buffer.data(), Buffer.size()));
   }
   else log.msg("%.*s", int(Buffer.size()), Buffer.data());
}

//*********************************************************************************************************************

static ERR compress_folder(extCompression *Self, std::string Location, std::string Path)
{
   kt::Log log(__FUNCTION__);

   log.branch("Compressing folder \"%s\" to \"%s\"", Location.c_str(), Path.c_str());

   auto file = objFile::create { fl::Path(Location) };
   if (not file.ok()) return log.warning(file.error);

   if (((file->Flags & FL::LINK) != FL::NIL) and ((Self->Flags & CMF::NO_LINKS) IS CMF::NIL)) {
      log.msg("Folder is a link.");
      return compress_file(Self, Location, Path, true);
   }

   if (Self->OutputID) {
      std::ostringstream out;
      out << "  Compressing folder \"" << Location << "\".";
      print(Self, out.str());
   }

   // Send feedback if requested to do so

   CompressionFeedback feedback(FDB::COMPRESS_FILE, Self->FileIndex, Location.c_str(), Path.c_str());

   auto error = compression_feedback(Self, feedback);
   Self->FileIndex++;
   if (error IS ERR::Skip) return ERR::Okay;
   if (error != ERR::Okay) return error;

   // Following links can lead back to a folder that is already being compressed.

   std::string resolved;
   if ((Self->Flags & CMF::NO_LINKS) != CMF::NIL) {
      if ((error = ResolvePath(Location, RSF::NIL, &resolved)) != ERR::Okay) return log.warning(error);
      if (resolved.ends_with('/') or resolved.ends_with('\\')) resolved.pop_back();
      if (std::ranges::find(Self->ActiveFolders, resolved) != Self->ActiveFolders.end()) return log.warning(ERR::Loop);
   }

   Self->ActiveFolders.push_back(std::move(resolved));
   auto leave_folder = kt::Defer([Self] { Self->ActiveFolders.pop_back(); });

   if (not Path.empty()) {
      ZipFile entry(Path);
      ZipRewrite rewrite;
      if ((error = start_zip_entry(Self, entry.Name, rewrite, entry.Offset)) != ERR::Okay) return error;
      entry.Timestamp = zip_timestamp(*file);
      if ((error = commit_zip_entry(Self, rewrite, entry)) != ERR::Okay) return error;
   }

   return compress_children(Self, Location, Path, {});
}

//********************************************************************************************************************

static ERR compress_children(extCompression *Self, const std::string &Location, const std::string &Path,
   std::string_view Pattern)
{
   DirInfo *dir;
   auto flags = Pattern.empty() ? RDF::FILE|RDF::FOLDER|RDF::QUALIFY : RDF::FILE;
   auto error = OpenDir(Location, flags, &dir);
   if (error != ERR::Okay) return error;
   auto close_dir = kt::Defer([dir] { FreeResource(dir); });

   while ((error = ScanDir(dir)) IS ERR::Okay) {
      auto scan = dir->Info;
      if ((not Pattern.empty()) and (not wildcmp(Pattern, scan->Name))) continue;

      // With NO_LINKS, linked files and folders are archived as the content that they refer to.

      bool link = ((scan->Flags & RDF::LINK) != RDF::NIL) and ((Self->Flags & CMF::NO_LINKS) IS CMF::NIL);
      if (((scan->Flags & RDF::FOLDER) != RDF::NIL) and (not link)) {
         error = compress_folder(Self, Location + scan->Name, Path + scan->Name);
      }
      else if (((scan->Flags & RDF::FILE) != RDF::NIL) or link) {
         error = compress_file(Self, Location + scan->Name, Path, link);
      }
      if (error != ERR::Okay) return error;
   }

   return (error IS ERR::EndOfSequence) ? ERR::Okay : error;
}

//*********************************************************************************************************************

static ERR compress_file(extCompression *Self, std::string Location, std::string Path, bool Link)
{
   kt::Log log(__FUNCTION__);

   log.branch("Compressing file \"%s\" to \"%s\"", Location.c_str(), Path.c_str());

   uint32_t dataoffset = 0;
   std::string filename;
   int i;

   auto defer = kt::Defer([Self] { Self->FileIndex++; });

   // Open the source file for reading only

   auto file = objFile::create { fl::Path(Location), fl::Flags(Link ? FL::NIL : FL::READ) };

   if (!file.ok()) {
      if (Self->OutputID) {
         std::ostringstream out;
         out << "  Error opening file \"" << Location << "\".";
         print(Self, out.str());
      }
      return log.warning(file.error);
   }

   // The File class follows links that have a valid target, so the link itself has to be read directly.

   std::string symlink;
   if (Link) {
      auto source = std::string_view(Location);
      if (source.ends_with('/') or source.ends_with('\\')) source.remove_suffix(1);
      std::string link_path;
      if (auto err = ResolvePath(source, RSF::NO_FOLLOW, &link_path); err != ERR::Okay) {
         return log.warning(err);
      }

      std::error_code link_error;
      symlink = std::filesystem::read_symlink(link_path, link_error).string();
      if (link_error or symlink.empty()) return log.warning(ERR::Read);
   }

   // Determine the name that will be used for storing this file

   i = Location.size();
   if ((Location.back() IS '/') or (Location.back() IS '\\')) i--; // Ignore trailing slashes for symbolically linked folders
   while ((i > 0) and (Location[i-1] != ':') and (Location[i-1] != '/') and (Location[i-1] != '\\')) i--;

   if (!Path.empty()) {
      filename.assign(Path);
      filename.append(Location, i);
   }
   else filename.assign(Location, i);

   if ((Link) and (filename.back() IS '/')) filename.pop_back();

   // Send feedback

   CompressionFeedback fb(FDB::COMPRESS_FILE, Self->FileIndex, Location.c_str(), filename.c_str());
   auto error = ERR::Okay;
   if (Link) fb.OriginalSize = symlink.size();
   else if ((error = file->getSize(fb.OriginalSize)) != ERR::Okay) return error;
   error = compression_feedback(Self, fb);
   if (error IS ERR::Skip) return ERR::Okay;
   if (error != ERR::Okay) return error;

   // Send informative output to the user

   if (Self->OutputID) {
      std::ostringstream out;
      out << "  Compressing file \"" << Location << "\".";
      print(Self, out.str());
   }

   // Seek to the position at which this new file will be added

   ZipRewrite rewrite;
   if ((error = start_zip_entry(Self, filename, rewrite, dataoffset)) != ERR::Okay) return error;
   auto output = rewrite.Output ? rewrite.Output : Self->FileIO;
   if ((error = acSeekStart(output, dataoffset)) != ERR::Okay) return error;

   // Initialise the compression algorithm

   auto &zip = Self->Zip;
   int level = std::clamp(Self->CompressionLevel / 10, 0, 9);
   if (zip.deflate_init(level, -MAX_WBITS) != Z_OK) return ERR::InvalidData;
   Self->ZipOutput = output;
   auto reset_zip = kt::Defer([Self, &zip] {
      zip.reset();
      Self->ZipOutput = nullptr;
   });

   zip->next_out  = Self->Output.data();
   zip->avail_out = SIZE_COMPRESSION_BUFFER;

   // Allocate the file entry structure and set up some initial variables.

   ZipFile entry(filename);

   entry.Offset = dataoffset;

   if ((not Link) and ((Self->Flags & CMF::NO_LINKS) IS CMF::NIL) and ((file->Flags & FL::LINK) != FL::NIL)) {
      std::string_view target;
      if (file->getLink(target) IS ERR::Okay) symlink.assign(target);
   }

   if (not symlink.empty()) {
      log.msg("Note: File \"%s\" is a symbolic link to \"%s\"", filename.c_str(), symlink.c_str());
      entry.Flags |= ZIP_LINK;
   }

   entry.Timestamp = zip_timestamp(*file);

   PERMIT permissions;
   if (!file->getPermissions(permissions)) {
      if ((permissions & PERMIT::USER_READ) != PERMIT::NIL)   entry.Flags |= ZIP_UREAD;
      if ((permissions & PERMIT::GROUP_READ) != PERMIT::NIL)  entry.Flags |= ZIP_GREAD;
      if ((permissions & PERMIT::OTHERS_READ) != PERMIT::NIL) entry.Flags |= ZIP_OREAD;

      if ((permissions & PERMIT::USER_WRITE) != PERMIT::NIL)   entry.Flags |= ZIP_UWRITE;
      if ((permissions & PERMIT::GROUP_WRITE) != PERMIT::NIL)  entry.Flags |= ZIP_GWRITE;
      if ((permissions & PERMIT::OTHERS_WRITE) != PERMIT::NIL) entry.Flags |= ZIP_OWRITE;

      if ((permissions & PERMIT::USER_EXEC) != PERMIT::NIL)   entry.Flags |= ZIP_UEXEC;
      if ((permissions & PERMIT::GROUP_EXEC) != PERMIT::NIL)  entry.Flags |= ZIP_GEXEC;
      if ((permissions & PERMIT::OTHERS_EXEC) != PERMIT::NIL) entry.Flags |= ZIP_OEXEC;
   }

   entry.Flags &= 0xffffff00; // Do not write anything to the low order bits, they have meaning exclusive to MSDOS

   // Skip over the PKZIP header that will be written for this file (we will be updating the header later).

   std::vector<int8_t> header_space(HEAD_LENGTH + entry.Name.size() + entry.Comment.size());
   if (not rewrite.Output) Self->ArchiveModified = true;
   if ((error = write_zip_data(output, header_space)) != ERR::Okay) return error;

   // Specify the limitations of our buffer so that the compression routine doesn't overwrite its boundaries.  Then
   // start the compression of the input file.

   if (entry.Flags & ZIP_LINK) {
      // Compress the symbolic link to the zip file, rather than the data
      zip->next_in   = (Bytef *)symlink.data();
      zip->avail_in  = symlink.size();
      if (deflate(zip.get(), Z_NO_FLUSH) != Z_OK) {
         log.warning("Failure during data compression.");
         return ERR::Compression;
      }
      entry.CRC = GenCRC32(entry.CRC, (APTR)symlink.data(), symlink.size());
   }
   else {
      struct acRead read = {
         .Buffer = std::span<int8_t>((int8_t *)Self->Input.data(), SIZE_COMPRESSION_BUFFER)
      };
      for (;;) {
         if ((error = Action(AC::Read, *file, &read)) != ERR::Okay) return error;
         if (not read.Result) break;

         zip->next_in  = Self->Input.data();
         zip->avail_in = read.Result;

         while (zip->avail_in) {
            if (!zip->avail_out) {
               if ((error = write_zip_output(Self)) != ERR::Okay) return error;

               fb.CompressedSize = zip->total_out;
               fb.Progress       = zip->total_in;
               error = compression_feedback(Self, fb);
               if (error IS ERR::Skip) return ERR::Okay;
               if (error != ERR::Okay) return error;
            }

            if (deflate(zip.get(), Z_NO_FLUSH) != Z_OK) {
               log.warning("Failure during data compression.");
               return ERR::Compression;
            }
         }

         entry.CRC = GenCRC32(entry.CRC, Self->Input.data(), read.Result);
      }
   }

   if ((error = finish_zip_stream(Self)) != ERR::Okay) return error;

   // Finalise entry details

   entry.CompressedSize = zip->total_out;
   entry.OriginalSize   = zip->total_in;

   if (entry.OriginalSize > 0) entry.DeflateMethod = 8;
   else {
      entry.DeflateMethod = 0;
      entry.CompressedSize = 0;
   }

   if (fb.Progress < fb.OriginalSize) {
      fb.CompressedSize = entry.CompressedSize;
      fb.Progress       = fb.OriginalSize;
      error = compression_feedback(Self, fb);
      if (error IS ERR::Skip) return ERR::Okay;
      if (error != ERR::Okay) return error;
   }

   return commit_zip_entry(Self, rewrite, entry);
}

//*********************************************************************************************************************

static ERR remove_zip_files(extCompression *Self, std::string_view Pattern)
{
   auto matches = [Pattern](const ZipFile &Entry) { return wildcmp(Pattern, Entry.Name); };
   if (not std::ranges::any_of(Self->Files, matches)) return ERR::Okay;

   ZipRewrite rewrite;
   auto error = rewrite.prepare(Self, [&](const ZipFile &Entry) {
      if (not matches(Entry)) return false;
      if (Self->OutputID) {
         std::ostringstream out;
         out << "Removing file \"" << Entry.Name << "\".";
         print(Self, out.str());
      }
      return true;
   });
   return (error IS ERR::Okay) ? rewrite.publish(Self) : error;
}

//*********************************************************************************************************************
// Scans a zip file and adds file entries to the Compression object.
//
// This technique goes to the end of the zip file and reads the file entries from a huge table.  This is very fast, but
// if the zip file is damaged or partially downloaded, it will fail.  In the event that the directory is unavailable,
// the function will fallback to scan_zip().

static const uint32_t MAX_FAST_SCAN_LIST_SIZE = 64 * 1024 * 1024;

static ERR fast_scan_zip(extCompression *Self)
{
   kt::Log log(__FUNCTION__);
   ziptail tail;

   log.traceBranch();

   if (acSeek(Self->FileIO, TAIL_LENGTH, SEEK::END) != ERR::Okay) return ERR::Seek; // Surface error, fail
   if (acRead(Self->FileIO, std::span<int8_t>((int8_t *)&tail, TAIL_LENGTH)) != ERR::Okay) {
      return ERR::Read; // Surface error, fail
   }

   if (0x06054b50 != tail.header) {
      // Tail not available, use the slow scanner instead
      return scan_zip(Self);
   }

#ifndef REVERSE_BYTEORDER
   tail.filecount  = le16_cpu(tail.filecount);
   tail.listsize   = le32_cpu(tail.listsize);
   tail.listoffset = le32_cpu(tail.listoffset);
#endif

   int64_t file_size;
   if (Self->FileIO->getSize(file_size) != ERR::Okay) return scan_zip(Self);
   if ((file_size < 0) or (uint64_t(tail.listoffset) > uint64_t(file_size))) return scan_zip(Self);
   if (uint64_t(tail.listsize) > uint64_t(file_size) - uint64_t(tail.listoffset)) return scan_zip(Self);
   if (tail.listsize > MAX_FAST_SCAN_LIST_SIZE) return scan_zip(Self);

   if (acSeek(Self->FileIO, tail.listoffset, SEEK::START) != ERR::Okay) return ERR::Seek;

   int total_files = 0;
   if (tail.filecount IS 0) return ERR::Okay;
   if ((tail.filecount > 0) and (tail.listsize < uint32_t(tail.filecount) * LIST_LENGTH)) return scan_zip(Self);

   std::vector<uint8_t> list(tail.listsize);

   log.trace("Reading end-of-central directory from index %d, %d bytes.", tail.listoffset, tail.listsize);
   int read_result;
   if ((acRead(Self->FileIO, std::span<int8_t>((int8_t *)list.data(), list.size()), &read_result) != ERR::Okay) or
      (read_result != int(tail.listsize))) {
      return scan_zip(Self);
   }

   auto list_pos = list.data();
   auto list_end = list.data() + list.size();

   for (int i=0; i < tail.filecount; i++) {
      if (uint64_t(list_end - list_pos) < LIST_LENGTH) {
         log.warning("Zip file has corrupt end-of-file signature.");
         Self->Files.clear();
         return scan_zip(Self);
      }

      uint32_t signature;
      copymem(list_pos, &signature, sizeof(signature));

      if (0x02014b50 != signature) {
         log.warning("Zip file has corrupt end-of-file signature.");
         Self->Files.clear();
         return scan_zip(Self);
      }

      auto scan = (zipentry *)(list_pos + sizeof(signature));

#ifndef REVERSE_BYTEORDER
      scan->deflatemethod  = le16_cpu(scan->deflatemethod);
      scan->timestamp      = le32_cpu(scan->timestamp);
      scan->crc32          = le32_cpu(scan->crc32);
      scan->compressedsize = le32_cpu(scan->compressedsize);
      scan->originalsize   = le32_cpu(scan->originalsize);
      scan->namelen        = le16_cpu(scan->namelen);
      scan->extralen       = le16_cpu(scan->extralen);
      scan->commentlen     = le16_cpu(scan->commentlen);
      scan->diskno         = le16_cpu(scan->diskno);
      scan->ifile          = le16_cpu(scan->ifile);
      scan->attrib         = le32_cpu(scan->attrib);
      scan->offset         = le32_cpu(scan->offset);
#endif

      auto entry_size = uint64_t(LIST_LENGTH) + scan->commentlen + scan->namelen + scan->extralen;
      if (entry_size > uint64_t(list_end - list_pos)) {
         log.warning("Zip file has corrupt end-of-file signature.");
         Self->Files.clear();
         return scan_zip(Self);
      }

      total_files++;

      ZipFile zf;

      zf.NameLen        = scan->namelen;
      zf.CommentLen     = scan->commentlen;
      zf.CompressedSize = scan->compressedsize;
      zf.OriginalSize   = scan->originalsize;
      zf.DeflateMethod  = scan->deflatemethod;
      zf.Timestamp      = scan->timestamp;
      zf.CRC            = scan->crc32;
      zf.Offset         = scan->offset;

      if (scan->ostype IS ZIP_KOTUKU) zf.Flags = scan->attrib;
      else zf.Flags = 0;

      // Read string information

      STRING str = STRING(list_pos) + LIST_LENGTH;
      // Get rid of any useless './' prefix that sometimes make their way into zip files.
      if ((scan->namelen >= 2) and (str[0] IS '.') and (str[1] IS '/')) {
         zf.Name.assign(str+2, scan->namelen-2);
      }
      else zf.Name.assign(str, scan->namelen);

      zf.Comment.assign(str + scan->namelen + scan->extralen, scan->commentlen);

      if (zf.Flags & ZIP_LINK);
      else if ((!zf.OriginalSize) and (not zf.Name.empty()) and (zf.Name.back() IS '/')) zf.IsFolder = true;

      Self->Files.push_back(zf);

      list_pos += entry_size;
   }

   return ERR::Okay;
}

//*********************************************************************************************************************
// Scans a zip file and adds file entries to the Compression object.

static ERR scan_zip(extCompression *Self)
{
   kt::Log log(__FUNCTION__);

   log.traceBranch();

   if (acSeek(Self->FileIO, 0.0, SEEK::START) != ERR::Okay) return log.warning(ERR::Seek);

   int type, result;
   int total_files = 0;
   while (!fl::ReadLE(Self->FileIO, &type)) {
      if (type IS 0x04034b50) {
         // PKZIP file header entry detected

         if (acSeek(Self->FileIO, (double)HEAD_COMPRESSEDSIZE-4, SEEK::CURRENT) != ERR::Okay) return log.warning(ERR::Seek);

         struct {
            uint32_t compressedsize;
            uint32_t originalsize;
            uint16_t namelen;
            uint16_t extralen;
         } header;

         if (acRead(Self->FileIO, std::span<int8_t>((int8_t *)&header, sizeof(header)), &result) != ERR::Okay) {
            return log.warning(ERR::Read);
         }

#ifndef REVERSE_BYTEORDER
         header.compressedsize = le32_cpu(header.compressedsize);
         header.originalsize   = le32_cpu(header.originalsize);
         header.namelen        = le16_cpu(header.namelen);
         header.extralen       = le16_cpu(header.extralen);
#endif

         if (acSeekCurrent(Self->FileIO, header.compressedsize + header.namelen + header.extralen) != ERR::Okay) return log.warning(ERR::Seek);
      }
      else if (type IS 0x02014b50) {
         // PKZIP list entry detected

         total_files++;

         zipentry zipentry;
         if (acRead(Self->FileIO, std::span<int8_t>((int8_t *)&zipentry, sizeof(zipentry)), &result) != ERR::Okay) {
            return log.warning(ERR::Read);
         }

#ifndef REVERSE_BYTEORDER
         zipentry.deflatemethod  = le16_cpu(zipentry.deflatemethod);
         zipentry.timestamp      = le32_cpu(zipentry.timestamp);
         zipentry.crc32          = le32_cpu(zipentry.crc32);
         zipentry.compressedsize = le32_cpu(zipentry.compressedsize);
         zipentry.originalsize   = le32_cpu(zipentry.originalsize);
         zipentry.namelen        = le16_cpu(zipentry.namelen);
         zipentry.extralen       = le16_cpu(zipentry.extralen);
         zipentry.commentlen     = le16_cpu(zipentry.commentlen);
         zipentry.diskno         = le16_cpu(zipentry.diskno);
         zipentry.ifile          = le16_cpu(zipentry.ifile);
         zipentry.attrib         = le32_cpu(zipentry.attrib);
         zipentry.offset         = le32_cpu(zipentry.offset);
#endif

         ZipFile entry;

         entry.Name.resize(zipentry.namelen);
         if (acRead(Self->FileIO, std::span<int8_t>((int8_t *)entry.Name.data(), entry.Name.size()), &result) !=
             ERR::Okay) return log.warning(ERR::Read);

         if (zipentry.extralen > 0) { // Not currently used
            std::string extra(zipentry.extralen, '\0');
            struct acRead read = { std::span<int8_t>((int8_t *)extra.data(), extra.size()) };
            if (Action(AC::Read, Self->FileIO, &read) != ERR::Okay) return log.warning(ERR::Read);
         }

         if (zipentry.commentlen > 0) {
            entry.Comment.resize(zipentry.commentlen);
            if (acRead(Self->FileIO, std::span<int8_t>((int8_t *)entry.Comment.data(), entry.Comment.size()),
                &result) != ERR::Okay) return log.warning(ERR::Read);
         }

         entry.NameLen        = zipentry.namelen;
         entry.CommentLen     = zipentry.commentlen;
         entry.CompressedSize = zipentry.compressedsize;
         entry.OriginalSize   = zipentry.originalsize;
         entry.DeflateMethod  = zipentry.deflatemethod;
         entry.Timestamp      = zipentry.timestamp;
         entry.CRC            = zipentry.crc32;
         entry.Offset         = zipentry.offset;

         if (zipentry.ostype IS ZIP_KOTUKU) entry.Flags = zipentry.attrib;
         else entry.Flags = 0;

         // Get rid of any useless './' prefix that sometimes make their way into zip files

         if ((entry.Name[0] IS '.') and (entry.Name[1] IS '/')) {
            entry.Name.erase(0, 2);
         }

         if (entry.Flags & ZIP_LINK);
         else if ((!entry.OriginalSize) and (entry.Name.back() IS '/')) entry.IsFolder = true;

         Self->Files.push_back(entry);
      }
      else if (type IS 0x06054b50) {
         // PKZIP end of file directory signature detected
         log.trace("End of central directory signature detected.");
         break; // End the loop
      }
      else {
         // Unrecognised PKZIP data
         log.warning("Unrecognised PKZIP entry $%.8x in the central directory.", type);
         return ERR::InvalidData;
      }
   }

   log.trace("Detected %d files.", total_files);
   return ERR::Okay;
}

//*********************************************************************************************************************

static ERR send_feedback(extCompression *Self, CompressionFeedback *Feedback)
{
   kt::Log log(__FUNCTION__);
   ERR error;

   if (!Self->Feedback.defined()) return ERR::Okay;

   if (Self->Feedback.stale()) { // The callback context has been terminated; drop the subscription lazily.
      Self->Feedback.unpin();
      Self->Feedback.clear();
      return ERR::Okay;
   }

   if (Self->Feedback.isC()) {
      auto routine = (ERR (*)(extCompression *, CompressionFeedback *, APTR Meta))Self->Feedback.Routine;
      kt::SwitchContext context(Self->Feedback.Context);
      error = routine(Self, Feedback, Self->Feedback.Meta);
   }
   else if (Self->Feedback.isScript()) {
      if (sc::Call(Self->Feedback, std::to_array<ScriptArg>({
         { "Compression", Self, FD_OBJECTPTR },
         { "CompressionFeedback:Feedback", Feedback, FD_POINTER|FD_STRUCT }
      }), error) != ERR::Okay) error = ERR::Function;
   }
   else {
      log.warning("Callback function structure does not specify a recognised Type.");
      error = ERR::Terminate;
   }

   return error;
}

//*********************************************************************************************************************

static ERR write_zip_directory(objFile *File, const std::list<ZipFile> &Files)
{
   if (Files.empty()) return acSeekStart(File, 0);

   uint32_t listoffset;
   auto error = zip_entry_end(File, Files.back(), listoffset);
   if (error != ERR::Okay) return error;
   if ((error = acSeekStart(File, listoffset)) != ERR::Okay) return error;

   // Write out the central directory

   uint32_t listsize  = 0;
   uint16_t filecount = 0;
   for (auto &chain : Files) {
      uint8_t elist[sizeof(glList)];
      copymem(glList, elist, sizeof(glList));

      wrb<uint16_t>(chain.DeflateMethod, elist+LIST_METHOD);
      wrb<uint32_t>(chain.Timestamp, elist+LIST_TIMESTAMP);
      wrb<uint32_t>(chain.CRC, elist+LIST_CRC);
      wrb<uint32_t>(chain.CompressedSize, elist+LIST_COMPRESSEDSIZE);
      wrb<uint32_t>(chain.OriginalSize, elist+LIST_FILESIZE);
      wrb<uint16_t>(chain.Name.size(), elist+LIST_NAMELEN);
      wrb<uint16_t>(0, elist+LIST_EXTRALEN);
      wrb<uint16_t>(chain.Comment.size(), elist+LIST_COMMENTLEN);
      wrb<uint16_t>(0, elist+LIST_DISKNO);
      wrb<uint16_t>(0, elist+LIST_IFILE);
      wrb<uint32_t>(chain.Flags, elist+LIST_ATTRIB);
      wrb<uint32_t>(chain.Offset, elist+LIST_OFFSET);

      auto header = std::span((const int8_t *)elist, LIST_LENGTH);
      auto name = std::span((const int8_t *)chain.Name.data(), chain.Name.size());
      if ((error = write_zip_data(File, header)) != ERR::Okay) return error;
      if ((error = write_zip_data(File, name)) != ERR::Okay) return error;
      if (not chain.Comment.empty()) {
         auto comment = std::span((const int8_t *)chain.Comment.data(), chain.Comment.size());
         if ((error = write_zip_data(File, comment)) != ERR::Okay) return error;
      }

      listsize += LIST_LENGTH + chain.Name.size() + chain.Comment.size();
      filecount++;
   }

   uint8_t tail[sizeof(glTail)];
   copymem(glTail, tail, sizeof(glTail));

   wrb<uint16_t>(filecount,  tail + TAIL_FILECOUNT); // File count for this file
   wrb<uint16_t>(filecount,  tail + TAIL_TOTALFILECOUNT); // Total file count across all parts of the archive
   wrb<uint32_t>(listsize,   tail + TAIL_FILELISTSIZE);
   wrb<uint32_t>(listoffset, tail + TAIL_FILELISTOFFSET);
   return write_zip_data(File, std::span((const int8_t *)tail, TAIL_LENGTH));
}

//********************************************************************************************************************

static void write_eof(extCompression *Self)
{
   if ((Self->FileIO) and (not Self->isDerived()) and Self->ArchiveModified) {
      // Discard any tail left by a failed or cancelled append.
      auto file = Self->FileIO;
      if ((write_zip_directory(file, Self->Files) IS ERR::Okay) and
          (file->setSize(file->Position) IS ERR::Okay)) Self->ArchiveModified = false;
   }
}

//*********************************************************************************************************************

void zipfile_to_item(ZipFile &ZF, CompressedItem &Item)
{
   clearmem(&Item, sizeof(Item));

   decode_zip_timestamp(ZF.Timestamp, Item.Modified);
   Item.Path            = ZF.Name.c_str();
   Item.OriginalSize    = ZF.OriginalSize;
   Item.CompressedSize  = ZF.CompressedSize;

   if (ZF.Flags & ZIP_LINK) Item.Flags |= FL::LINK;
   else {
      if (!Item.OriginalSize) {
         if (ZF.Name.back() IS '/') Item.Flags |= FL::FOLDER;
         else Item.Flags |= FL::FOLDER;
      }
      else Item.Flags |= FL::FILE;
   }

   if (ZF.Flags & ZIP_SECURITY) Item.Permissions = zip_flags_to_permissions(ZF.Flags);
}
