//////////////////////////////////////////////////////////////////////////////
// Project:     Mahogany - cross platform e-mail GUI client
// File name:   MailFolderCC.h: declaration of MailFolderCC class
// Purpose:     handling of mail folders with c-client lib
// Author:      Karsten Ballüder
// Modified by:
// Created:     1997
// CVS-ID:      $Id$
// Copyright:   (C) 1997-2001 by Karsten Ballüder (ballueder@gmx.net)
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef MAILFOLDERCC_H
#define MAILFOLDERCC_H

#ifndef   USE_PCH
#  include "Mcclient.h"
#endif // USE_PCH

#include "MThread.h"

#include "MailFolderCmn.h"

#include <wx/fontenc.h>    // for wxFontEncoding

#include <functional>
#include <string>
#include <vector>

// fwd decls
class ASMailFolder;
class MailFolderCC;

// ----------------------------------------------------------------------------
// helper classes
// ----------------------------------------------------------------------------

/**
   MailFolder class, implemented with the C-client library.

   This class implements the functionality defined by the MailFolder
   parent class by using the c-client library for mailbox access. It
   handles all the callbacks from the library and routes them to the
   relevant objects by using a static list of objects and associated
   MAILSTREAM pointers.
*/
class MailFolderCC : public MailFolderCmn
{
public:
   /** @name Constructors and destructor */
   //@{
   static MailFolder *OpenFolder(const MFolder *mfolder,
                                 const String& login,
                                 const String& password,
                                 OpenMode openmode,
                                 wxFrame *frame);

   //@}

   /** Phyically deletes this folder.
       @return true on success
   */
   static bool DeleteFolder(const MFolder *mfolder);

   static bool Rename(const MFolder *mfolder, const String& name);

   static long ClearFolder(const MFolder *folder);

   /**
      Get the names of the direct subfolders of the given IMAP folder.

      Unlike ListFolders(), this function is synchronous and doesn't require
      the folder to be opened, which is useful if it can't be, e.g. because
      it can't contain any messages. It uses a new connection to the server,
      so shouldn't be called often.

      Only the subfolders which can contain messages are returned.

      @param mfolder the IMAP folder to list the subfolders of
      @return the names of the subfolders relative to this folder, empty if
         there are none or on error, which is logged by c-client
    */
   static std::vector<String> ListSubfolders(const MFolder *mfolder);

   static bool CheckStatus(const MFolder *folder);

   /// return the directory of the newsspool:
   static String GetNewsSpool(void);

   /// wrapper for FindFolder() version below
   static MailFolderCC *FindFolder(const MFolder* mfolder);

   /// checks whether a folder with that path exists
   static MailFolderCC *FindFolder(const String& path, const String& login);

   /** Checks if it is OK to exit the application now.
        @param which Will either be set to empty or a '\n' delimited
        list of folders which are in critical sections.
   */
   static bool CanExit(String *which);

   void Close(bool mayLinger = true) override;

   bool Suspend() override;
   bool Resume() override;

   bool IsOpened(void) const override { return m_MailStream != nullptr; }

   bool IsReadOnly(void) const override;
   bool CanSetFlag(int flags) const override;

   /** return the full folder name
       @return the folder's name
   */
   String GetName(void) const override;

   /// return the folder type
   MFolderType GetType(void) const override;

   /// return the folder flags
   int GetFlags(void) const override;

   /// return full IMAP spec including the login name
   static String GetFullImapSpec(const MFolder *folder, const String& login);

   /** Get the profile.
       @return Pointer to the profile.
   */
   Profile *GetProfile(void) const override { return m_Profile; }

   /// Checks if the folder is in a critical section.
   bool IsInCriticalSection(void) const override { return m_InCritical; }

   ServerInfoEntry *CreateServerInfo(const MFolder *folder) const override;

   /// @name Folder operations
   //@{

   // count various kinds of messages
   unsigned long CountNewMessages(void) const override;
   unsigned long CountRecentMessages(void) const override;
   unsigned long CountUnseenMessages(void) const override;
   unsigned long CountDeletedMessages(void) const override;

   // uid -> msgno
   MsgnoType GetMsgnoFromUID(UIdType uid) const override;

   /** get message header
       @param uid mesage uid
       @return message header information class
   */
   Message *GetMessage(unsigned long uid) const override;

   bool SetMessageFlag(unsigned long uid,
                       int flag,
                       bool set = true) override;

   /** Set flags on a sequence of messages. Possible flag values are MSG_STAT_xxx
       @param sequence the IMAP sequence
       @param flag flag to be set, e.g. "\\Deleted"
       @param set if true, set the flag, if false, clear it
       @return always true UNSUPPORTED!
   */
   bool SetSequenceFlag(SequenceKind kind,
                        const Sequence& sequence,
                        int flag,
                        bool set = true) override;

   /// override base class SaveMessages() to do server side copy if possible
   bool SaveMessages(const UIdArray *selections, MFolder *folder) override;

   bool AppendMessage(const Message & msg) override;

   bool AppendMessage(const String& msg) override;
   void ExpungeMessages(void) override;


   MsgnoArray *SearchByFlag(MessageStatus flag,
                            int flags = SEARCH_SET |
                                        SEARCH_UNDELETED,
                            MsgnoType last = 0) const override;

   UIdArray *SearchMessages(const SearchCriterium *crit, int flags) override;


   bool ThreadMessages(const ThreadParams& thrParams,
                       ThreadData *thrData) override;

   bool SortMessages(MsgnoType *msgnos, const SortParams& sortParams) override;


   /** Check whether mailbox has changed.
       @return FALSE on error
   */
   bool Ping(void) override;

   /** Perform a checkpoint on the folder. */
   void Checkpoint(void) override;

   //@}

   /** Get a listing of all mailboxes.

       DO NOT USE THIS FUNCTION, BUT ASMailFolder::ListFolders instead!!!

       @param asmf the ASMailFolder initiating the request
       @param pattern a wildcard matching the folders to list
       @param subscribed_only if true, only the subscribed ones
       @param reference implementation dependend reference
    */
   void ListFolders(class ASMailFolder *asmf,
                    const String &pattern = _T("*"),
                    bool subscribed_only = false,
                    const String &reference = wxEmptyString,
                    UserData ud = nullptr,
                    Ticket ticket = ILLEGAL_TICKET) override;

   /**@name Access control */
   //@{
   /** Locks a mailfolder for exclusive access. In multi-threaded mode
       it really locks it and always returns true. In single-threaded
       mode it returns false if we cannot get a lock.
       @return TRUE if we have the lock
   */
   bool Lock(void) const override;
   /** Releases the lock on the mailfolder. */
   void UnLock(void) const override;
   /// Is folder locked?
   bool IsLocked(void) const override;
   //@}

   /**@name Functions to get an overview of messages in the folder. */
   //@{
   unsigned long GetMessageCount() const override;

   MsgnoType GetHeaderInfo(ArrayHeaderInfo& headers,
                           const Sequence& seq) override;
   //@}

   char GetFolderDelimiter() const override;

   /**
      @name Low level functions used for address books synchronization.

      These functions are not part of MailFolder interface as they are only
      needed for the real (i.e. not virtual) folders and are designed to be
      efficient even for big IMAP folders, which is why they work with the
      UIDs and the raw message texts.

      All of them log the errors and return false or UID_ILLEGAL on error.
    */
   //@{

   /// Return the UIDVALIDITY value of the folder.
   UIdType GetUIDValidity() const;

   /// Get the UIDs of all messages in the folder, in increasing order.
   bool GetAllUIDs(UIdArray& uids) const;

   /**
      Get the number of messages in the folder and the UID of the last one.

      This needs at most a single server request to get the UID, if it is
      not known yet. The UID is set to 0 if the folder is empty.
    */
   bool GetMessageCountAndLastUID(MsgnoType& count, UIdType& uid) const;

   /// Function called by GetMessageIdsAfter() for each message.
   using MessageIdCallback =
      std::function<void (UIdType uid, const char *messageId)>;

   /**
      Get the Message-IDs of all messages with UIDs greater than the given one.

      The envelopes of all messages are retrieved using a single request to
      the server, so this is much more efficient than getting the headers of
      each message.

      The callback is called for each message in the increasing UID order,
      the message ID is null if the message doesn't have any.
    */
   bool GetMessageIdsAfter(UIdType uidAfter,
                           const MessageIdCallback& callback) const;

   /**
      Get the full text of the message, as is, without marking it as seen.
    */
   bool GetRawMessage(UIdType uid, std::string& text) const;

   /**
      Append the messages, which must use CRLF line endings, to the folder.

      If the server supports MULTIAPPEND extension (RFC 3502), all messages
      are appended using a single command.

      @param messages the message texts
      @param flags the flags to set for all messages, combination of
         MailFolder::MSG_STAT_xxx constants
    */
   bool AppendRawMessages(const std::vector<std::string>& messages,
                          int flags);
   //@}

   // unused for now
#if 0
   /**
      check whether a folder can have subfolders
   */
   static bool HasInferiors(const String &imapSpec,
                            const String &user,
                            const String &pw);
#endif // 0

   /** @name Functions used by MessageCC for read progress. */
   //@{
   /**
     Prepare for reading the given amount of data from folder.

     @param total the amount of bytes to be read
    */
   void StartReading(unsigned long total);

   /**
     Called when data is read
    */
   void EndReading();
   //@}

   /**
      For use by class MessageCC only

      @return MAILSTREAM of the folder
   */
   MAILSTREAM *Stream(void) const { return m_MailStream; }

   /**
     Methods for use by CCEventReflector only: see the comment in
     MailFolderCC.cpp for more details.
   */
   //@{

   /// called to process new mail in the folder (filter it, ...)
   void OnNewMail();

   /// called to generate MsgStatus event for many messages at once
   void OnMsgStatusChanged();

   //@}

private:
   /** @name Constructors and such */
   //@{
   /// private constructor, does basic initialisation
   MailFolderCC(const MFolder *mfolder, wxFrame *frame);

   /// Common code for constructors
   void Create(MFolderType type, int flags);

   /// code common to Create() and Close()
   void Init();

   /// destructor closes the folder automatically
   ~MailFolderCC();
   //@}

   /** @name Opening/closing the folders */
   //@{
   /** Try to open the mailstream for this folder.
       @return true on success
   */
   bool Open(OpenMode openmode = Normal);

   /// physically create the file (MF_FILE or MF_MH) folder
   void CreateFileFolder();

   /// check (and delete if requested) for the lock on this file folder
   bool CheckForFileLock();

   /**
       Check if we still have a connection to the folder.

       c-client may close the mail stream if it detects connection loss in some
       other, even unrelated, operation, so we need to check that our stream is
       still opened before using it.

       This function will return true if the stream is alive or false and log
       an error message if connection to it was lost.
    */
   bool CheckConnection() const;

   //@}

   /** @name Message counting */
   //@{
   /// perform the search, return number of messages found
   unsigned long SearchAndCountResults(struct search_program *pgm) const;

   /**
     common part of the various Search() functions: calls c-client
     mail_search()

     @param pgm the search program
     @param flags either SEARCH_UID or SEARCH_MSGNO
     @return array containing either UIDs or msgnos of the found messages
   */
   MsgnoArray *DoSearch(struct search_program *pgm,
                        int flags = SEARCH_MSGNO) const;

   /// called by CountAllMessages() to perform actual counting
   bool DoCountMessages(MailFolderStatus *status) const override;
   //@}

   /// Update the timeout values from a profile
   void UpdateTimeoutValues(void);

   /// apply all timeout values
   void ApplyTimeoutValues(void);

   /// helper of OverviewHeader
   static String ParseAddress(struct mail_address *adr);

   /**
     Called from GetHeaderInfo() to process one header

     @return false to abort overview generation, true to continue.
   */
   bool OverviewHeaderEntry(class OverviewData *overviewData,
                            struct message_cache *elt,
                            struct mail_envelope *env);

   /** We remember the last folder to enter a critical section, helps
       to find crashes.*/
   static String ms_LastCriticalFolder;

   /// Build the sequence string from the array of message uids
   static String BuildSequence(const UIdArray& messages);

   /**
      Try to create folder if it hadn't been created yet, returns true if the
      folder could be created and opened successfully or false if the folder
      had to be created but its creation failed.

      @param folder to create/open
      @param parent parent window for the password prompt dialog in interactive
         mode or NULL
      @param pStream will be filled with a valid stream if not NULL and
                     if we indeed created the folder (and will be NULL if we
                     didn't do anything)
      @return false if the folder couldn't be created
   */
   static bool CreateIfNeeded(const MFolder *folder,
                              wxFrame *parent,
                              MAILSTREAM **pStream = nullptr);

   /// just do mail_ping() on the opened folder, return TRUE if ok
   bool PingOpenedFolder();

   /**
     Called when the folder was closed not in result of calling our Close():
     this will reset m_MailStream to NIL, call Close() to clean up and notyf
     the outside world about our closure
   */
   void ForceClose();

   /// Updates the folder status after some messages were expunged
   void UpdateMsgFlagsOnExpunge(MsgnoType msgnoExpunged);

   /// Updates the status of a single message.
   void UpdateMessageStatus(MsgnoType msgno, int statusNew);

   /// update the folder after appending messages to it
   void UpdateAfterAppend();

   /**
      Don't consider any messages currently in the folder as new mail.

      This is used for the messages copied to this folder by the user: they
      shouldn't be filtered nor reported as new mail.
    */
   void MarkAllAsReported();

   /// return true if we're processing new mail in this folder right now
   bool IsProcessingNewMail() const { return m_mutexNewMail.IsLocked(); }

   void ReadConfig(MailFolderCmn::MFCmnOptions& config) override;

   /// fill mailstatus with the results of c-client mail_status() call
   static bool DoCheckStatus(const MFolder *folder,
                             struct mbx_status *mailstatus);

   /**
      @name Notification handlers

      These handles are called from inside c-client and so no other calls to
      c-client should be made from them. Normally they should just quickly
      update the internal state and maybe post an event to ourselves which will
      be processed (thanks to CCEventReflector) by OnXXX() methods.
    */
   //@{

   /// called when the number of the messages in the folder changes
   void HandleMailExists(struct mail_stream *stream, MsgnoType msgnoMax);

   /// called when the given msgno is expunged from the folder
   void HandleMailExpunge(MsgnoType msgno);

   /// called when the flags of the given message change
   void HandleMsgFlags(MsgnoType msgno);

   //@}

   // members (mostly) from here on
   // -----------------------------

   /** @name Authentification info */
   //@{

   /// The following is also called by SendMessageCC for ESMTP authentication
   static void SetLoginData(const String &user, const String &pw);

   /// do we have login/password?
   bool HasLogin() const { return !m_login.empty() && !m_password.empty(); }

   /// set login data (possibly asking the user about it) if needed, return
   /// false if we don't have login/password and so can't continue
   static bool SetLoginDataIfNeeded(const MFolder *mfolder,
                                    String *login = nullptr);

   //@}

   /// initialise c-client library
   static void CClientInit(void);

   /** @name Mail folder parameters */
   //@{

   /// the object containing all our parameters
   MFolder *m_mfolder;

   /// Full folder spec for c-client
   String m_ImapSpec;

   /// the folder name delimiter, (char)-1 if unknown yet
   char m_chDelimiter;

   /// the profile we use for our options
   Profile *m_Profile;

   /**
     Note that login/password may be different from m_mfolder data (i.e. what
     GetLogin()/Password() return) if the user had chosen to not store them in
     the config but enters them interactively.
    */

   /// username to use for opening this folder
   String m_login;

   /// password to use for opening this folder
   String m_password;

   //@}

   /** @name Mail folder state */
   //@{

   /// mailstream associated with this folder
   MAILSTREAM *m_MailStream;

   /// the number of messages as we know it
   MsgnoType m_nMessages;

   /// the number of messages expunged since the folder was opened
   unsigned long m_countExpunged = 0;

   /// last seen UID
   UIdType m_uidLast;

   /// last seen UID of a new message
   UIdType m_uidLastNew;

   /// UID validity (in IMAP/c-client sense) for this folder
   UIdType m_uidValidity;

   //@}

   /** @name Temporary operation parameters */
   //@{

   /**
      If we are searching, this points to an UIdArray where to store
      the entries found.
   */
   UIdArray *m_SearchMessagesFound;

   /**
      Data used by ListFolders().

      This pointer is not NULL only inside ListFolders() call.
    */
   class ListFoldersData
   {
   public:
      ListFoldersData(ASMailFolder *asmf,
                      const String& rootSpec,
                      Ticket ticket,
                      UserData ud);
      ~ListFoldersData();

      ASMailFolder *GetFolder() const { return m_ASMailFolder; }
      const String& GetRootSpec() const { return m_RootSpec; }
      Ticket GetTicket() const { return m_Ticket; }
      UserData GetData() const { return m_UserData; }

   private:
      ASMailFolder *m_ASMailFolder;
      String m_RootSpec;
      Ticket   m_Ticket;
      UserData m_UserData;
   } *m_listData;

   //@}

   /** @name Locking and other semaphores */
   //@{

   /// Is this folder in a critical c-client section?
   bool m_InCritical;

   /// when this mutex is locked, this folder can't be accessed at all
   MMutex m_mutexExclLock;

   /// locked while we're processing the new mail which just arrived
   MMutex m_mutexNewMail;

   //@}

   /** @name functions for mapping mailstreams and objects
       These functions enable the class to map incoming events from
       the  c-client library to the object associated with that event.
       */
   //@{

   /// lookup object in map by its stream
   static MailFolderCC *LookupObject(const MAILSTREAM *stream);

   //@}

   /** @name c-client parameters */
   //@{
   /// IMAP lookahead value
   int m_LookAhead;
   /// TCP/IP open timeout in seconds.
   int m_TcpOpenTimeout;
   /// TCP/IP read timeout in seconds.
   int m_TcpReadTimeout;
   /// TCP/IP write timeout in seconds.
   int m_TcpWriteTimeout;
   /// TCP/IP close timeout in seconds.
   int m_TcpCloseTimeout;
   /// rsh connection timeout in seconds.
   int m_TcpRshTimeout;
   /// ssh connection timeout in seconds.
   int m_TcpSshTimeout;
   /// the path to rsh
   String m_RshPath;
   /// the path to ssh
   String m_SshPath;
   //@}

   friend bool MailFolderCCInit();
   friend void MailFolderCCCleanup();

   friend class SendMessageCC;

public:
   DEBUG_DEF
   MOBJECT_DEBUG(MailFolderCC)

public:
   /** @name common callback routines
       They all take a stram argument and the number of a message.
       Do not call them, they are only for use by the c-client library!
   */
   //@{

   /// this message matches a search
   static void mm_searched(MAILSTREAM *stream, unsigned long number);

   /// tells program that there are this many messages in the mailbox
   static void mm_exists(MAILSTREAM *stream, unsigned long number);

   /** deliver stream message event
       @param stream mailstream
       @param str message str
       @param errflg error level
       */
   static void mm_notify(MAILSTREAM *stream,
                         const String& str,
                         long errflg);

   /** this mailbox name matches a listing request
       @param stream mailstream
       @param delim   character that separates hierarchies
       @param name    mailbox name
       @param attrib   mailbox attributes
       */
   static void mm_list(MAILSTREAM *stream,
                       char delim,
                       const String& name,
                       long attrib);

   /** matches a subscribed mailbox listing request
       @param stream   mailstream
       @param delim   character that separates hierarchies
       @param name   mailbox name
       @param attrib   mailbox attributes
       */
   static void mm_lsub(MAILSTREAM *stream,
                       char delim,
                       const String& name,
                       long attrib);

   /** status of mailbox has changed
       @param stream   mailstream
       @param mailbox    mailbox name for this status
       @param status   structure with new mailbox status
       */
   static void mm_status(MAILSTREAM *stream,
                         const String& mailbox,
                         MAILSTATUS *status);

   /** log a message
       @param str   message string
       @param errflg   error level
       @param mf if non-NULL the folder
       */
   static void mm_log(const String& str, long errflg, MailFolderCC *mf = nullptr);

   /** log a debugging message
       @param str    message string
       */
   static void mm_dlog(const String& str);

   /** get user name and password
       @param   mb   parsed mailbox specification
       @param   user    pointer where to return username
       @param   pwd   pointer where to return password
       @param    trial   number of prior login attempts
       */
   static void mm_login(NETMBX *mb, char *user, char *pwd, long trial);

   /** alert that c-client will run critical code
       @param   stream   mailstream
   */
   static void mm_critical(MAILSTREAM *stream);

   /**   no longer running critical code
   @param   stream mailstream
     */
   static void mm_nocritical(MAILSTREAM *stream);

   /** unrecoverable write error on mail file
       @param   stream   mailstream
       @param   errcode   OS error code
       @param   serious   non-zero: c-client cannot undo error
       @return   abort flag: if serious error and abort non-zero: abort, else retry
       */
   static long mm_diskerror(MAILSTREAM *stream, long errcode, long serious);

   /** program is about to crash!
       @param   str   message string
       */
   static void mm_fatal(char *str);

   /// gets called when messages were deleted
   static void mm_expunged(MAILSTREAM *stream, unsigned long number);

   /// gets called when flags for a message have changed
   static void mm_flags(MAILSTREAM *stream, unsigned long number);
   //@}
};

#endif // MAILFOLDERCC_H

